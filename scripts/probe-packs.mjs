#!/usr/bin/env node
// SkitLauncher diagnostic: report the on-disk magic bytes of upstream's native agent packs
// (native/assets-local/content/agents/*.pack) inside the published release packs. If upstream
// changes the pack container again, this shows up in the CI probe draft instead of surfacing
// as a user-facing "invalid pack signature" when a round prepares its assets.
// Usage: node scripts/probe-packs.mjs <openVaim-manifest.json> [probe.txt]
import fs from "node:fs";
import zlib from "node:zlib";

const manifestPath = process.argv[2];
const outPath = process.argv[3] || "probe.txt";
if (!manifestPath) throw new Error("manifest path is required");
const manifest = JSON.parse(fs.readFileSync(manifestPath, "utf8"));
// Every agent pack, plus a sample of up to 3 packs from each other content directory
// (equipment, weapons, effects...), so a new pack container anywhere shows up here first.
const allPacks = manifest.files.filter(
  (f) => f.path.startsWith("native/assets-local/content/") && f.path.endsWith(".pack"),
);
const perDir = new Map();
for (const f of allPacks) {
  const dir = f.path.slice(0, f.path.lastIndexOf("/"));
  const list = perDir.get(dir) || [];
  if (list.length < 3 || dir.endsWith("/agents")) list.push(f);
  perDir.set(dir, list);
}
const targets = [...perDir.values()].flat();

async function rangeBytes(f, start, end) {
  const url = `https://github.com/unkwsr/open-aim/releases/download/${f.tag}/openVaim-pack-${f.part}.bin`;
  const headers = { Range: `bytes=${start}-${end}` };
  let r = await fetch(url, { headers, redirect: "manual" });
  if (r.status >= 300 && r.status < 400) r = await fetch(r.headers.get("location"), { headers });
  if (r.status !== 206 && r.status !== 200) throw new Error(`HTTP ${r.status} for ${f.path}`);
  const buf = Buffer.from(await r.arrayBuffer());
  return r.status === 200 ? buf.subarray(start, end + 1) : buf;
}

const lines = [`agent packs in manifest: ${targets.length}`];
for (const f of targets) {
  try {
    let head;
    if (f.gz && f.length > 8 * 1024 * 1024) {
      head = await rangeBytes(f, f.offset, f.offset + 15);
      lines.push(`${f.path} size=${f.size} len=${f.length} gz=${f.gz} (large gzipped; stored bytes) magic-hex=${head.toString("hex")}`);
      continue;
    }
    if (f.gz) {
      const raw = await rangeBytes(f, f.offset, f.offset + f.length - 1);
      head = zlib.gunzipSync(raw).subarray(0, 48);
    } else {
      head = await rangeBytes(f, f.offset, Math.min(f.offset + 47, f.offset + f.length - 1));
    }
    const ascii = [...head]
      .map((c) => (c >= 32 && c < 127 ? String.fromCharCode(c) : "."))
      .join("");
    lines.push(
      `${f.path} size=${f.size} len=${f.length} gz=${f.gz} magic="${ascii.slice(0, 16)}" hex=${head
        .subarray(0, 16)
        .toString("hex")}`,
    );
  } catch (e) {
    lines.push(`${f.path} ERROR ${e.message}`);
  }
}
const text = lines.join("\n") + "\n";
fs.writeFileSync(outPath, text);
console.log(text);
