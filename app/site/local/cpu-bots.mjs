// CPU Bots (SkitLauncher mod): bot-vs-bot combat for 5v5-style scenarios.
//
// Allied bots (spawnerId "cpu-ally-*") push with the player using ordinary path
// behaviour; each match the team "calls" a random site (A or B, like a Valorant
// attack) and this module points the allied template's path behaviour at the
// called route. Allied bots fight enemy bots here (their shooter behaviour is
// flagged cpuTeam and skipped by the web shooter; the native engine's shooter
// handles the same flag itself). The player can turn ally fire off with the
// ALLIES FIRE pill (globalThis.__aimCpuAlliesFire === false). Enemy bots
// (spawnerId "cpu-enemy-*") keep the built-in shooter behaviour against the
// player, and additionally fight allied bots through this module. Team is
// derived from the spawner id so no custom fields have to survive save/load.
//
// Called once per simulation tick from the game bundle, right beside the
// auto-trades hook. Damage uses the game's own weapon damage table.
const HEAD_H = 1.62; // head centre height above position+offset (matches eye height)
const MAX_RANGE = 70;

// Default attack routes (from the player spawn to each site), used unless the
// scenario's rules.cpuBots.routes carries its own.
const DEFAULT_ROUTES = {
  a: [
    { x: -40, y: 4, z: -46 }, { x: -49.2, y: 4, z: -47.8 }, { x: -51.6, y: 4, z: -63 },
    { x: -53.9, y: 4, z: -63 }, { x: -63.1, y: 4.4, z: -70.1 }, { x: -70.7, y: 5, z: -70.2 },
    { x: -73.3, y: 5, z: -67.3 },
  ],
  b: [
    { x: -46.6, y: 4, z: -30.5 }, { x: -53.5, y: 4, z: -24.1 }, { x: -55.6, y: 2, z: -12.3 },
    { x: -53.6, y: 1, z: 10.3 }, { x: -53.7, y: 1, z: 14.6 }, { x: -56.5, y: 1, z: 6.8 },
    { x: -70.1, y: 1, z: 6.7 }, { x: -76.6, y: 3, z: 2.5 }, { x: -80.5, y: 3, z: 4.6 },
    { x: -81.6, y: 1, z: 21.5 }, { x: -86.3, y: 1, z: 18 },
  ],
};

let teamSite = null; // chosen once per match, reset when no allies are in the scene

const eyeOf = (a) => ({
  x: a.position.x + a.offset.x,
  y: a.position.y + a.offset.y + HEAD_H * (a.scale ?? 1),
  z: a.position.z + a.offset.z,
});
const dist = (p, q) => Math.hypot(p.x - q.x, p.y - q.y, p.z - q.z);
const teamOf = (a) =>
  a.spawnerId?.startsWith("cpu-ally-") ? "ally" : a.spawnerId?.startsWith("cpu-enemy-") ? "enemy" : null;

function rnd(actor, lo, hi) {
  const r = actor.rng;
  if (r && typeof r.range === "function") return r.range(lo, hi);
  if (r && typeof r.next === "function") return lo + r.next() * (hi - lo);
  return lo + Math.random() * (hi - lo);
}

export function cpuBotsTick({ rules, actors, templates, tick, now, sightBlocked, damageFn, healthOf, events }) {
  const allies = [], enemies = [];
  for (const a of actors) {
    const t = teamOf(a);
    if (t === "ally") allies.push(a);
    else if (t === "enemy") enemies.push(a);
  }
  if (!allies.length) { teamSite = null; return; }
  if (!enemies.length) return;

  if (!teamSite) {
    // The team calls a site, like a Valorant attack (rules.cpuBots.site can force one).
    const routes = rules?.routes && typeof rules.routes === "object" ? rules.routes : DEFAULT_ROUTES;
    const sites = Object.keys(routes).filter((k) => Array.isArray(routes[k]) && routes[k].length);
    teamSite = sites.includes(rules?.site)
      ? rules.site
      : sites[Math.floor(Math.random() * sites.length)] || "a";
    const route = routes[teamSite];
    const seen = new Set();
    for (const a of allies) {
      if (seen.has(a.templateId)) continue;
      seen.add(a.templateId);
      const tpl = templates?.get(a.templateId);
      for (const b of tpl?.behaviors ?? []) {
        if (b.kind === "path") b.waypoints = route; // path behaviour reads the config each tick
      }
    }
  }

  const fight = (team, foes) => {
    for (const a of team) {
      if (!a.alive) continue;
      const st = (a.behavior.cpuBot ??= { credits: 3900, kills: 0, nextShotAt: 0, targetId: null });
      const ae = eyeOf(a);
      let best = null, bd = Infinity;
      for (const f of foes) {
        if (!f.alive) continue;
        const fe = eyeOf(f), d = dist(ae, fe);
        if (d > MAX_RANGE || d >= bd || sightBlocked(ae, fe)) continue;
        bd = d; best = f;
      }
      if (!best) { st.targetId = null; continue; }
      if (st.targetId !== best.id) {
        st.targetId = best.id;
        st.nextShotAt = Math.max(st.nextShotAt, now + rnd(a, 0.35, 0.7)); // reaction time
      }
      if (now < st.nextShotAt) continue;
      st.nextShotAt = now + rnd(a, 0.26, 0.55); // fire interval of the bought weapon
      const hitChance = Math.max(0.18, 0.62 - bd * 0.006);
      if (rnd(a, 0, 1) > hitChance) continue;
      const hp = healthOf(best);
      if (hp === null || hp === undefined) continue;
      const weapon = templates.get(a.templateId)?.body?.weapon ?? "vandal";
      const zone = rnd(a, 0, 1) < 0.22 ? "head" : "body";
      const dmg = damageFn(weapon, zone, bd);
      const left = hp - dmg;
      best.health = left;
      if (left <= 0 && best.alive) {
        best.alive = false;
        best.killedTick = tick;
        st.kills += 1;
        st.credits += 300; // kill reward, like a bought round economy
        events?.push({ tick, kind: "kill", actorId: best.id });
      }
    }
  };

  if (globalThis.__aimCpuAlliesFire !== false) fight(allies, enemies); // allies fight enemies (never the player)
  fight(enemies, allies); // enemies fight allies (their player shots stay built-in)
}
