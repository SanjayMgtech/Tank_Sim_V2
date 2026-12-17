// Turns an Unreal CSV profiler capture into a short summary.
//   node summarize.js <capture.csv> <skipSeconds> <label> <resolution>
// Drops the first <skipSeconds> of frames (map load, AI spawn), then reports frame rate, frame-time
// percentiles, which thread/GPU is the limit, and the costliest game-thread and GPU items.
const fs = require("fs");
const [csvPath, skipArg = "25", label = "run", res = "?"] = process.argv.slice(2);
const lines = fs.readFileSync(csvPath, "utf8").split(/\r?\n/);
const header = lines[0].split(",").map((s) => s.trim());
const rows = [];
for (let i = 1; i < lines.length; i++) {
  const cells = lines[i].split(",");
  if (cells.length < 2 || isNaN(parseFloat(cells[0]))) break; // footer: repeated header + metadata
  rows.push(cells.map(Number));
}
const col = (name) => header.indexOf(name);
const iFrame = col("FrameTime");
if (iFrame < 0) { console.log("No FrameTime column in " + csvPath); process.exit(1); }

let t = 0, start = 0;
const skipMs = parseFloat(skipArg) * 1000;
while (start < rows.length && t < skipMs) t += rows[start++][iFrame];
const kept = rows.slice(start);
if (kept.length < 100) { console.log(`Only ${kept.length} frames after the skip - run longer.`); process.exit(1); }

const avg = (i) => (i < 0 ? NaN : kept.reduce((s, r) => s + (r[i] || 0), 0) / kept.length);
const ft = kept.map((r) => r[iFrame]).sort((a, b) => a - b);
const pct = (p) => ft[Math.min(ft.length - 1, Math.floor((p / 100) * ft.length))];
const f1 = (v) => (isNaN(v) ? "  -  " : v.toFixed(2).padStart(6));

const avgFrame = avg(iFrame);
const threads = {
  "Game thread": avg(col("GameThreadTime")),
  "Render thread": avg(col("RenderThreadTime")),
  "RHI thread": avg(col("RHIThreadTime")),
  GPU: avg(col("GPUTime")),
};
const limit = Object.entries(threads).filter(([, v]) => !isNaN(v)).sort((a, b) => b[1] - a[1])[0];

const top = (prefix, n) =>
  header
    .map((h, i) => [h, i])
    .filter(([h]) => h.startsWith(prefix))
    .map(([h, i]) => [h.slice(prefix.length), avg(i)])
    .filter(([, v]) => v > 0.05)
    .sort((a, b) => b[1] - a[1])
    .slice(0, n);

const out = [];
out.push(`Benchmark "${label}" - ${res}, ${kept.length} frames over ${(kept.reduce((s, r) => s + r[iFrame], 0) / 1000).toFixed(0)} s (first ${skipArg} s dropped)`);
out.push(`FPS avg ${(1000 / avgFrame).toFixed(1)} | frame ms avg ${f1(avgFrame)}  p50 ${f1(pct(50))}  p95 ${f1(pct(95))}  p99 ${f1(pct(99))}  worst ${f1(ft[ft.length - 1])}`);
out.push(`Threads ms avg: ` + Object.entries(threads).map(([k, v]) => `${k} ${f1(v).trim()}`).join(" | "));
if (limit) out.push(`Limit: ${limit[0]} (${limit[1].toFixed(2)} ms of ${avgFrame.toFixed(2)} ms)`);
out.push(`VR target: 11.1 ms per frame (90 Hz), for TWO eyes - desktop must have big headroom.`);
const gt = top("Exclusive/GameThread/", 8);
if (gt.length) out.push("Game thread top: " + gt.map(([k, v]) => `${k} ${v.toFixed(2)}`).join(", "));
const gpu = top("GPU/", 8);
if (gpu.length) out.push("GPU top: " + gpu.map(([k, v]) => `${k} ${v.toFixed(2)}`).join(", "));
const misc = ["DrawCall/RHI/Total", "RHI/DrawCalls", "RHI/PrimitivesDrawn", "Ticks/Total", "View/Primitives Visible"]
  .map((n) => [n, avg(col(n))]).filter(([, v]) => !isNaN(v));
if (misc.length) out.push("Counts avg: " + misc.map(([k, v]) => `${k} ${v.toFixed(0)}`).join(", "));
out.push(`CSV: ${csvPath}`);
console.log(out.join("\n"));
