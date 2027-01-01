#!/usr/bin/env node
// SkitLauncher diagnostic: bytes-level recon of upstream's AIMLOCK1 pack container
// (native/assets-local/content/agents/weapon-melee.pack, core-motion.pack in the v2.0.0
// release packs). Prints the header, signature scan hits and entropy so the container
// format can be implemented. Only runs on workflow_dispatch (see fork-release.yml).
import fs from "node:fs";

const manifestPath = process.argv[2];
const outPath = process.argv[3] || "lockprobe.txt";
const manifest = JSON.parse(fs.readFileSync(manifestPath, "utf8"));
const wanted = [
  "native/assets-local/content/agents/weapon-melee.pack",
  "native/assets-local/content/agents/core-motion.pack",
  "native/assets-local/content/equipment/weapon-bucky.pack",
];

async function fetchEntry(f) {
  const url = `https://github.com/unkwsr/open-aim/releases/download/${f.tag}/openVaim-pack-${f.part}.bin`;
  const headers = { Range: `bytes=${f.offset}-${f.offset + f.length - 1}` };
  let r = await fetch(url, { headers, redirect: "manual" });
  if (r.status >= 300 && r.status < 400) r = await fetch(r.headers.get("location"), { headers });
  if (r.status !== 206 && r.status !== 200) throw new Error(`HTTP ${r.status} for ${f.path}`);
  const buf = Buffer.from(await r.arrayBuffer());
  return r.status === 200 ? buf.subarray(f.offset, f.offset + f.length) : buf;
}

const hex = (buf) => [...buf].map((b) => b.toString(16).padStart(2, "0")).join(" ");
const lines = [];
for (const path of wanted) {
  const f = manifest.files.find((x) => x.path === path);
  if (!f) { lines.push(`${path}: NOT IN MANIFEST`); continue; }
  try {
    const data = await fetchEntry(f);
    lines.push(`== ${path} size=${f.size} fetched=${data.length} gz=${f.gz}`);
    lines.push(`head128: ${hex(data.subarray(0, 128))}`);
    const u32 = (o) => data.readUInt32LE(o);
    const u64 = (o) => data.readBigUInt64LE(o).toString();
    lines.push(`u32le @8=${u32(8)} @12=${u32(12)} @16=${u32(16)} @20=${u32(20)} @24=${u32(24)} @28=${u32(28)} @32=${u32(32)}`);
    lines.push(`u64le @8=${u64(8)} @12=${u64(12)} @16=${u64(16)} @24=${u64(24)} @32=${u64(32)}`);
    for (const sig of ["AIMVALPK", "AIMVALZ1", "AIMLOCK1", "AVTEX001"]) {
      const hits = [];
      let i = data.indexOf(sig);
      while (i >= 0 && hits.length < 8) { hits.push(i); i = data.indexOf(sig, i + 1); }
      lines.push(`sig ${sig}: offsets ${hits.join(",") || "none"}`);
    }
    for (const [name, bytes] of [["zstd", [0x28, 0xb5, 0x2f, 0xfd]], ["gzip", [0x1f, 0x8b]], ["zlib", [0x78, 0x9c]]]) {
      const hits = [];
      outer: for (let i = 0; i + bytes.length <= Math.min(data.length, 262144); i++) {
        for (let j = 0; j < bytes.length; j++) if (data[i + j] !== bytes[j]) continue outer;
        hits.push(i);
        if (hits.length >= 8) break;
      }
      lines.push(`sig ${name}: offsets ${hits.join(",") || "none"}`);
    }
    // single-byte XOR test: does any offset decode to AIMVALPK under one repeating byte?
    const magic = Buffer.from("AIMVALPK");
    const xorHits = [];
    for (let off = 0; off < 65536 && off + 8 <= data.length && xorHits.length < 8; off++) {
      const key = data[off] ^ magic[0];
      let ok = true;
      for (let j = 1; j < 8; j++) if ((data[off + j] ^ key) !== magic[j]) { ok = false; break; }
      if (ok) xorHits.push(`off=${off} key=0x${key.toString(16)}`);
    }
    lines.push(`xor->AIMVALPK: ${xorHits.join(", ") || "none"}`);
    const sample = data.subarray(64, 4096);
    lines.push(`distinct bytes in [64,4096): ${new Set(sample).size}`);
    lines.push(`tail32: ${hex(data.subarray(data.length - 32))}`);
  } catch (e) {
    lines.push(`${path}: ERROR ${e.message}`);
  }
}
const text = lines.join("\n") + "\n";
fs.writeFileSync(outPath, text);
console.log(text);
