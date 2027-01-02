# Films the T-72 demo shots on Sumerpur. Start it with film.sh; notes: Docs/claude/demo-video.md
import unreal, math, traceback, os, json
W=unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_saved_dir())+'DemoVideo/'; B='/Game/YI_TankCollection/Blueprint/Tank_T72/Controller/BP_T72_Controller_Chaos.BP_T72_Controller_Chaos_C'
HZ=int(os.environ.get('HZ','60')); EVERY=int(os.environ['EVERY']); OUT=W+os.environ['OUT']+'/'; ONLY=os.environ['ONLY'].split(',') if os.environ.get('ONLY') else None; os.makedirs(OUT,exist_ok=True)
GS=unreal.GameplayStatics; D=unreal.get_default_object(GS); M=unreal.MathLibrary; V=unreal.Vector; st={'i':0,'tel':[],'e':0}; log=lambda s: unreal.log_warning('VID '+s); RPM=unreal.TSInteriorGaugeSource.ENGINE_RPM
def brake(t,v,s):
    if v<0.6: s['done']=True
    return (0,0) if s.get('done') else (-1,0)
S3=(-409000,-155000,-13); S2=(-409000,-175000,39); RD=(-396750,-386500,-537)
# name, place, hull yaw, seconds, drive, warm-up drive, start filming when, camera: (angle at start, degrees a second, distance, height, look height, fov), 'world' or 'hull' (angle from the nose)
SH=[('pivot',S3,60,8,lambda t,v,s:(1,1) if t>.8 else (0,0),(0,0),lambda t,v:t>4,(112,3.5,1120,230,110,48),'world'),
    ('pivot_high',S3,20,6,lambda t,v,s:(1,1),(1,1),lambda t,v:t>5.5,(150,2,900,1250,40,52),'world'),
    ('turn3',S2,100,8,lambda t,v,s:(1,1) if t>1 else (1,0),(1,0),lambda t,v:v>13.5 or t>14,(110,4,1450,360,90,50),'world'),
    ('close',S2,-30,6,lambda t,v,s:(1,1) if t>.8 else (1,0),(1,0),lambda t,v:v>9.5 or t>12,(52,0,600,95,55,52),'hull'),
    ('road',RD,150,10,lambda t,v,s:(1,0) if t<4.5 else brake(t,v,s),(1,0),lambda t,v:v>=40 or t>32,(103,-1.5,1300,175,105,47),'world')]
if ONLY: SH=[s for s in SH if s[0] in ONLY]
def spawn(w,cls,tr):
    a=D.call_method('BeginDeferredActorSpawnFromClass',(w,cls,tr,unreal.SpawnActorCollisionHandlingMethod.ALWAYS_SPAWN,None,unreal.SpawnActorScaleMethod.OVERRIDE_ROOT_SCALE)); D.call_method('FinishSpawningActor',(a,tr,unreal.SpawnActorScaleMethod.OVERRIDE_ROOT_SCALE)); return a
def cmd(c): unreal.SystemLibrary.execute_console_command(st['w'],c)
def dark(a):
    for l in a.get_components_by_class(unreal.LocalLightComponent): l.set_intensity(0)
def place(a,cam,mode,t):
    ang,rate,dist,up,look,fov=cam; p=a.get_actor_location(); az=math.radians(ang+rate*max(t,0)+(a.get_actor_rotation().yaw if mode=='hull' else 0)); c=st['c']
    tz=p.z if 'tz' not in st else st['tz']+(p.z-st['tz'])*(3.5/HZ); st['tz']=tz
    q=V(p.x+dist*math.cos(az),p.y+dist*math.sin(az),tz+up)
    h=unreal.SystemLibrary.line_trace_single(st['w'],V(q.x,q.y,tz+1500),V(q.x,q.y,tz-1500),unreal.TraceTypeQuery.TRACE_TYPE_QUERY1,False,[a],unreal.DrawDebugTrace.NONE,True)
    if h and h.to_tuple()[4].z<tz+150: q.z=max(q.z,h.to_tuple()[4].z+60)
    if 'cz' in st: q.z=st['cz']+(q.z-st['cz'])*(3.5/HZ)
    st['cz']=q.z; c.set_actor_location_and_rotation(q,M.find_look_at_rotation(q,V(p.x,p.y,tz+look)),False,True); c.camera_component.set_field_of_view(fov)
def film(name,a,d):
    k=st.setdefault('fr',{}); f=k.get(name,0); k[name]=f+1; mv=a.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent); r=a.get_actor_rotation(); v=mv.get_forward_speed()*.036
    yr=(((r.yaw-st.get('ly',r.yaw)+540)%360)-180)*HZ; side=math.radians(yr)*139.5*.036; p=a.get_actor_location(); o=a.get_editor_property('engine_shake_offset')
    st['tel'].append((name,f,round(v,2),round(v+side,2),round(v-side,2),mv.get_current_gear(),round(r.pitch,3),round(yr,1),round(a.get_interior_gauge_value(RPM)),d[0],d[1],round(o.z,3),round(p.z,2),round(r.roll,3)))
    if f%EVERY==0: cmd('Shot filename="%s%s_%04d_.png"'%(OUT,name,f))
    if f%HZ==0: log('%s t%.0f %.1f km/h L %.1f R %.1f gear %d pitch %.1f rpm %.0f at %.0f,%.0f'%(name,f/HZ,v,v+side,v-side,mv.get_current_gear(),r.pitch,st['tel'][-1][8],p.x,p.y))
    return f+1
ECAM=(122,2,1080,190,110,48)
EP=['seat','leave','settle:4','film:stop:%d'%int(1.5*HZ),'seat','press','leave','film:stop:%d'%int(3.5*HZ)]
def engine(w,pc,now):
    s=EP[st['e']].split(':'); t=now-st['t0']; n=False; a=st.get('E'); crew=pc.get_assigned_tank()
    if s[0]=='seat':
        if crew: st['E']=crew; n=t>.3
        elif not st.get('ask') or now-st['ask']>1: st['ask']=now; cmd('TSRole Driver')
        if t>40: raise Exception('no seat')
    elif s[0]=='press': cmd('TSControl engine 0'); n=True
    elif s[0]=='leave':
        if crew and not st.get('clr'): cmd('TSTeam A'); st['clr']=True
        if not crew: st['clr']=False; n=True
        if t>5: raise Exception('still seated')
    elif s[0]=='settle': n=t>float(s[1])
    elif s[0]=='film':
        film(s[1],a,(0,0)); st['c2']=st.get('c2',0)+1; st['ft']=st.get('ft',0)+1/HZ
        if st['c2']>=int(s[2]): st['c2']=0; n=True
    if a: st['ly']=a.get_actor_rotation().yaw; dark(a); place(a,ECAM,'world',st.get('ft',0))
    if n: log('step %s %.1f'%(EP[st['e']],now)); st['e']+=1; st['t0']=now
def tick(dt):
    try:
        w=st.get('w')
        if not w:
            for q in unreal.ObjectIterator(unreal.World):
                if q.get_name()=='Sumerpur' and GS.get_player_controller(q,0): st['w']=q
            return
        now=GS.get_time_seconds(w); pc=GS.get_player_controller(w,0)
        if now<8: return
        if 'c' not in st:
            cls=unreal.load_object(None,B); unreal.get_default_object(cls).set_editor_property('Is Vehicle taken?',True); st['cls']=cls
            c=spawn(w,unreal.CameraActor,unreal.Transform(V(0,0,5000))); cc=c.camera_component; cc.set_editor_property('constrain_aspect_ratio',False); st['c']=c; st['t0']=now; c.get_editor_property('root_component').set_mobility(unreal.ComponentMobility.MOVABLE)
            pp=cc.get_editor_property('post_process_settings'); G=os.environ.get('GRADE','0.45,1.2,0.5').split(',')
            for k,x in (('auto_exposure_bias',float(G[0])),('color_gamma_shadows',unreal.Vector4(1,1,1,float(G[1]))),('film_toe',float(G[2]))): pp.set_editor_property('override_'+k,True); pp.set_editor_property(k,x)
            cc.set_editor_property('post_process_settings',pp); cc.set_editor_property('post_process_blend_weight',1.0)
        unreal.WidgetLayoutLibrary.remove_all_widgets(w)
        if pc.get_view_target()!=st['c']: pc.set_view_target_with_blend(st['c'],0)
        if (not ONLY or 'stop' in ONLY) and st['e']<len(EP): engine(w,pc,now); return
        if st['i']>=len(SH): json.dump(st['tel'],open(OUT+'tel.json','w')); log('DONE'); raise SystemExit
        name,(x,y,z),yaw0,secs,fn,pre,ready,cam,mode=SH[st['i']]
        if st.get('a') is None:
            st['a']=spawn(w,st['cls'],unreal.Transform(V(x,y,z+120),unreal.Rotator(0,0,yaw0),V(1,1,1))); st['t0']=now; st['roll']=False; st.pop('cz',None); st.pop('tz',None); st['s']={}; return
        a=st['a']; t=now-st['t0']; v=a.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent).get_forward_speed()*.036; yaw=a.get_actor_rotation().yaw; dark(a)
        d=pre if t>2.5 else (0,0)
        if not st['roll'] and t>3.5 and ready(t,v): st['roll']=True; st['t0']=now; t=0; st['ly']=yaw
        if st['roll']: d=fn(t,v,st['s'])
        a.get_component_by_class(unreal.TSTankControlComponent).call_method('ApplyDriveInputAuthority',(float(d[0]),float(d[1])))
        place(a,cam,mode,t if st['roll'] else 0)
        if st['roll']:
            n=film(name,a,d); st['ly']=yaw
            if n>=secs*HZ: st['i']+=1; a.destroy_actor(); st['a']=None
    except BaseException as e:
        if not isinstance(e,SystemExit): log(traceback.format_exc().replace('\n',' / ')); json.dump(st['tel'],open(OUT+'tel.json','w'))
        unreal.unregister_slate_post_tick_callback(st['h']); unreal.SystemLibrary.quit_game(st['w'],None,unreal.QuitPreference.QUIT,True)
st['h']=unreal.register_slate_post_tick_callback(tick)
