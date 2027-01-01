// THE PRACTICCY (SkitLauncher mod): silent aim toggle on Right Shift.
// When on, shots snap to the nearest visible enemy's head (no wall shots:
// visibility is raycast, so targets behind cover are never chosen). The flag
// rides the existing __aim* preference forwarding into the game worker.
(() => {
  const pill = document.createElement("div");
  pill.id = "practiccy-pill";
  pill.textContent = "THE PRACTICCY";
  pill.title = "Silent aim — toggle with Right Shift";
  Object.assign(pill.style, {
    position: "fixed", left: "14px", bottom: "14px", zIndex: "2147483647",
    padding: "6px 12px", borderRadius: "999px", font: "700 12px/1.4 system-ui, sans-serif",
    letterSpacing: "0.08em", color: "#0b0e14", background: "#8f97a3", opacity: "0.55",
    pointerEvents: "none", userSelect: "none", transition: "opacity .15s, background .15s",
  });
  document.documentElement.appendChild(pill);

  const paint = (on) => {
    pill.textContent = on ? "THE PRACTICCY • ON" : "THE PRACTICCY";
    pill.style.background = on ? "#ffd23f" : "#8f97a3";
    pill.style.opacity = on ? "1" : "0.55";
  };
  window.__aimPracticcyOn = false;

  window.addEventListener("keydown", (e) => {
    if (e.code !== "ShiftRight" || e.repeat) return;
    const on = !window.__aimPracticcyOn;
    window.__aimPracticcyOn = on;
    paint(on);
    try { window.__aimRefreshWorkerPreferences?.(); } catch {}
  }, true);

  // CPU Bots: turn allied bots' shooting on/off (they keep pushing either way).
  const alliesPill = document.createElement("button");
  alliesPill.id = "cpu-allies-fire-pill";
  alliesPill.type = "button";
  Object.assign(alliesPill.style, {
    position: "fixed", right: "14px", bottom: "14px", zIndex: "2147483647",
    padding: "6px 12px", borderRadius: "999px", border: "0", cursor: "pointer",
    font: "700 12px/1.4 system-ui, sans-serif", letterSpacing: "0.08em",
    color: "#0b0e14", background: "#8f97a3", opacity: "0.85",
  });
  const paintAllies = (on) => {
    alliesPill.textContent = on ? "ALLIES FIRE: ON" : "ALLIES FIRE: OFF";
    alliesPill.style.background = on ? "#8f97a3" : "#ff5a5a";
    alliesPill.style.opacity = on ? "0.85" : "1";
  };
  let alliesOn = true;
  try { alliesOn = localStorage.getItem("skit-cpu-allies-fire") !== "0"; } catch {}
  window.__aimCpuAlliesFire = alliesOn;
  paintAllies(alliesOn);
  alliesPill.title = "CPU Bots scenario: toggle whether your allied bots shoot (they still push)";
  alliesPill.addEventListener("click", () => {
    const on = window.__aimCpuAlliesFire === false; // currently off -> turn on
    window.__aimCpuAlliesFire = on;
    paintAllies(on);
    try { localStorage.setItem("skit-cpu-allies-fire", on ? "1" : "0"); } catch {}
    try { window.__aimRefreshWorkerPreferences?.(); } catch {}
  });
  document.documentElement.appendChild(alliesPill);
})();

// ESP overlay (loader feature): enemy boxes from the scene snapshot and/or the
// worker's streamed playerPose/botMarkers outputs. Web rounds only (native
// rounds render in the engine window above the page). Never throws.
window.__aimEspOn = false; // loader-baked default
(() => {
  try {
    const cv = document.createElement("canvas");
    cv.id = "practiccy-esp";
    Object.assign(cv.style, {
      position: "fixed", inset: "0", width: "100vw", height: "100vh",
      pointerEvents: "none", zIndex: "2147483646",
    });
    document.documentElement.appendChild(cv);
    const ctx = cv.getContext("2d");
    if (!ctx) return;
    const resize = () => { cv.width = innerWidth; cv.height = innerHeight; };
    addEventListener("resize", resize); resize();

    let pose = null, markers = null;
    try {
      const orig = Worker.prototype.addEventListener;
      if (!orig.__aimEspPatched) {
        orig.__aimEspPatched = true;
        Worker.prototype.addEventListener = function (type, listener, opts) {
          if (type !== "message" || typeof listener !== "function") return orig.apply(this, arguments);
          const wrap = (ev) => {
            try {
              const d = ev.data || {};
              const bag = d.values && typeof d.values === "object" ? d.values : d;
              if (bag.playerPose) pose = bag.playerPose;
              if (bag.botMarkers) markers = bag.botMarkers;
            } catch {}
            return listener.call(this, ev);
          };
          return orig.call(this, type, wrap, opts);
        };
      }
    } catch {}

    const isArr = (v) => Array.isArray(v) || ArrayBuffer.isView(v);
    const xyz = (v) => {
      if (!v || typeof v !== "object") return null;
      if (isArr(v) && v.length >= 3 && typeof v[0] === "number" && typeof v[1] === "number" && typeof v[2] === "number") return [v[0], v[1], v[2]];
      return [v.x, v.y, v.z].every((n) => typeof n === "number") ? [v.x, v.y, v.z] : null;
    };
    const num = (...cands) => { for (const c of cands) if (typeof c === "number" && isFinite(c)) return c; return null; };

    function draw() {
      requestAnimationFrame(draw);
      try {
        const W = cv.width, H = cv.height;
        if (window.__aimEspOn !== true) { ctx.clearRect(0, 0, W, H); return; }
        ctx.clearRect(0, 0, W, H);
        ctx.lineWidth = 1.5; ctx.font = "11px system-ui, sans-serif"; ctx.textAlign = "center";

        let camPos = null, yaw = null, pitch = null, fovV = null;
        const targets = []; // {p, head, label, sx, sy}
        let snap = null;
        try { snap = globalThis.__aimWorkerScene?.snapshot?.() || null; } catch {}
        if (snap && Array.isArray(snap.actors)) {
          const pl = snap.player || {};
          camPos = xyz(pl.position || pl.pos);
          yaw = num(pl.yaw); pitch = num(pl.pitch); fovV = num(pl.fov, pl.viewFov);
          const playerId = pl.id ?? null;
          for (const a of snap.actors) {
            if (!a || a.alive === false) continue;
            if (playerId !== null && a.id === playerId) continue;
            if (String(a.spawnerId || "").startsWith("cpu-ally")) continue;
            const p = xyz(a.position || a.pos); if (!p) continue;
            const off = xyz(a.offset) || [0, 0, 0];
            const sc = typeof a.scale === "number" ? a.scale : 1;
            targets.push({ p, head: [p[0] + off[0], p[1] + off[1] + 1.62 * sc, p[2] + off[2]], label: a.name || a.id || "" });
          }
        }
        if (!targets.length && markers && Array.isArray(markers.alive)) {
          for (const m of markers.alive) {
            if (!m || typeof m !== "object") continue;
            const p = xyz(m.pos || m.position || m.world);
            targets.push({ p, head: null, label: m.name || m.id || "", sx: num(m.sx, m.x), sy: num(m.sy, m.y) });
          }
        }
        if (!camPos && pose) camPos = xyz(pose.position || pose.pos);
        if (yaw === null && pose) yaw = num(pose.yaw);
        if (pitch === null && pose) pitch = num(pose.pitch);
        if (fovV === null && pose) fovV = num(pose.fov, pose.viewFov);
        if (fovV === null || fovV < 20 || fovV > 179) fovV = 103;

        const project = (p) => {
          if (!camPos || yaw === null || !p) return null;
          const cy = Math.cos(yaw), sy = Math.sin(yaw), cp = Math.cos(pitch || 0), sp = Math.sin(pitch || 0);
          const fwd = [-sy * cp, sp, -cy * cp];       // sim forward from yaw/pitch (y-up)
          const right = [cy, 0, -sy];
          const up = [sy * sp, cp, cy * sp];          // right x forward
          const dx = p[0] - camPos[0], dy = p[1] - camPos[1], dz = p[2] - camPos[2];
          const zc = dx * fwd[0] + dy * fwd[1] + dz * fwd[2];
          const xc = dx * right[0] + dy * right[1] + dz * right[2];
          const yc = dx * up[0] + dy * up[1] + dz * up[2];
          if (zc <= 0.1) return { behind: true, bearing: Math.atan2(xc, zc) };
          const tanV = Math.tan((fovV * Math.PI / 180) / 2), tanH = tanV * (W / H);
          return {
            x: (0.5 + 0.5 * (xc / zc) / tanH) * W,
            y: (0.5 - 0.5 * (yc / zc) / tanV) * H,
            dist: Math.hypot(dx, dy, dz),
          };
        };

        ctx.strokeStyle = "rgba(255,70,70,0.95)";
        ctx.fillStyle = "rgba(255,70,70,0.95)";
        for (const t of targets) {
          let feet = t.p ? project(t.p) : null;
          const scrX = typeof t.sx === "number" ? (t.sx <= 1 ? t.sx * W : t.sx) : null;
          const scrY = typeof t.sy === "number" ? (t.sy <= 1 ? t.sy * H : t.sy) : null;
          if ((!feet || feet.behind) && scrX !== null && scrY !== null) feet = { x: scrX, y: scrY, dist: 0 };
          if (!feet) continue;
          if (feet.behind) {
            if (typeof feet.bearing !== "number") continue;
            const R = Math.min(W, H) * 0.42, ang = feet.bearing;
            const ax = W / 2 + Math.sin(ang) * R, ay = H / 2 - Math.cos(ang) * R * 0.55;
            ctx.beginPath(); ctx.moveTo(ax, ay - 7); ctx.lineTo(ax + 6, ay + 5); ctx.lineTo(ax - 6, ay + 5); ctx.closePath(); ctx.fill();
            continue;
          }
          let bh = 54;
          if (t.head) {
            const hp = project(t.head);
            if (hp && !hp.behind) bh = Math.max(10, Math.min(420, feet.y - hp.y));
          } else if (feet.dist > 0) {
            bh = Math.max(18, Math.min(240, 1600 / Math.max(feet.dist, 1)));
          }
          const bw = bh * 0.45;
          if (feet.x < -90 || feet.x > W + 90 || feet.y < -90 || feet.y > H + 90) continue;
          ctx.strokeRect(feet.x - bw / 2, feet.y - bh, bw, bh);
          ctx.fillRect(feet.x - 1.5, feet.y - bh - 3, 3, 3);
          if (t.label) ctx.fillText(String(t.label), feet.x, feet.y - bh - 7);
        }
      } catch {}
    }
    requestAnimationFrame(draw);
  } catch {}
})();
