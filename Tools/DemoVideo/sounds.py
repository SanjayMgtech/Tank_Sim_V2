# Exports the two engine loops to Saved/DemoVideo/snd for edit.js. Notes: Docs/claude/demo-video.md
import unreal, os
O=unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_saved_dir())+'DemoVideo/snd/'; os.makedirs(O,exist_ok=True)
for n in ('SFX_Tank_Idle','SFX_Tank_Active'):
    a=unreal.load_asset('/Game/YI_TankCollection/Sounds/Master/'+n); t=unreal.AssetExportTask(); t.object=a; t.filename=O+'%s.wav'%n; t.automated=True; t.prompt=False; t.replace_identical=True; t.exporter=unreal.SoundExporterWAV() if hasattr(unreal,'SoundExporterWAV') else None
    unreal.log_warning('SND %s %s'%(n,unreal.Exporter.run_asset_export_task(t)))
