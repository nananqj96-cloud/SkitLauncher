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
