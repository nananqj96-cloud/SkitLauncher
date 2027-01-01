// CPU Bots (SkitLauncher mod): bot-vs-bot combat for 5v5-style scenarios.
//
// Allied bots (spawnerId "cpu-ally-*") are steered by this module: each match
// the team "calls" a random site (A or B, like a Valorant attack) and the
// allies push that route together, fighting enemy bots on the way. The player
// can turn ally fire off with the ALLIES FIRE pill (globalThis.__aimCpuAlliesFire
// === false) so only the player shoots. Enemy bots (spawnerId "cpu-enemy-*")
// keep the built-in shooter behaviour against the player, and additionally
// fight allied bots through this module. Team is derived from the spawner id
// so no custom fields have to survive scenario save/load.
//
// Called once per simulation tick from the game bundle, right beside the
// auto-trades hook. Damage uses the game's own weapon damage table.
const HEAD_H = 1.62; // head centre height above position+offset (matches eye height)
const MAX_RANGE = 70;
const PUSH_SPEED = 5.4; // m/s, same as the built-in path behaviour pushes

// Attack routes from the player spawn (-31, 4, -44.7) to each site, chained
// through known walkable lane spots from the Ascent attack scenarios.
const ROUTES = {
  a: [
    [-40, 4, -46], [-49.2, 4, -47.8], [-51.6, 4, -63], [-53.9, 4, -63],
    [-63.1, 4.4, -70.1],
  ],
  b: [
    [-46.6, 4, -30.5], [-53.5, 4, -24.1], [-55.6, 2, -12.3], [-53.6, 1, 10.3],
    [-53.7, 1, 14.6], [-56.5, 1, 6.8], [-70.1, 1, 6.7], [-76.6, 3, 2.5],
    [-80.5, 3, 4.6], [-81.6, 1, 21.5],
  ],
};
// Final site-entry points per site (allies spread onto these when they arrive).
const SITE_ENDS = {
  a: [[-63.1, 4.4, -70.1], [-70.7, 5, -70.2], [-73.3, 5, -67.3], [-64.2, 4.1, -51.9]],
  b: [[-81.6, 1, 21.5], [-86.3, 1, 18], [-82.7, -1, 25.3], [-80.8, 3, 4.7]],
};

let teamSite = null; // chosen once per match, reset when no allies are alive in scene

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

function face(a, dx, dz) {
  const yaw = Math.atan2(dx, dz);
  if (typeof a.facingYaw === "number" || "facingYaw" in a) a.facingYaw = yaw;
  if (typeof a.yaw === "number") a.yaw = yaw;
}

// Steer one allied bot along the called site's route.
function steer(a, st, dt, slot) {
  const route = ROUTES[teamSite];
  const end = SITE_ENDS[teamSite][slot % SITE_ENDS[teamSite].length];
  const pts = st.wi >= route.length ? [...route, end] : route;
  const wp = pts[Math.min(st.wi, pts.length - 1)];
  const dx = wp[0] - a.position.x, dy = wp[1] - a.position.y, dz = wp[2] - a.position.z;
  const d = Math.hypot(dx, dy, dz);
  if (d < 0.7) {
    if (st.wi < route.length) st.wi++;
    return; // arrived (at site end): hold position
  }
  const step = Math.min(d, PUSH_SPEED * (dt > 0 ? dt : 1 / 60));
  a.position.x += (dx / d) * step;
  a.position.y += (dy / d) * step;
  a.position.z += (dz / d) * step;
  face(a, dx, dz);
}

export function cpuBotsTick({ rules, actors, templates, tick, now, dt, sightBlocked, damageFn, healthOf, events }) {
  const allies = [], enemies = [];
  for (const a of actors) {
    const t = teamOf(a);
    if (t === "ally") allies.push(a);
    else if (t === "enemy") enemies.push(a);
  }
  if (!allies.length) { teamSite = null; return; }
  if (!enemies.length) return;
  if (!teamSite) {
    teamSite = rules?.site === "a" || rules?.site === "b"
      ? rules.site
      : Math.random() < 0.5 ? "a" : "b"; // the team calls a site, like a Valorant attack
  }

  // Push: steer every living ally along the called route.
  allies.forEach((a, i) => {
    if (!a.alive) return;
    const st = (a.behavior.cpuBot ??= { credits: 3900, kills: 0, nextShotAt: 0, targetId: null, wi: 0 });
    steer(a, st, dt, i);
  });

  const fight = (team, foes) => {
    for (const a of team) {
      if (!a.alive) continue;
      const st = (a.behavior.cpuBot ??= { credits: 3900, kills: 0, nextShotAt: 0, targetId: null, wi: 0 });
      const ae = eyeOf(a);
      let best = null, bd = Infinity;
      for (const f of foes) {
        if (!f.alive) continue;
        const fe = eyeOf(f), d = dist(ae, fe);
        if (d > MAX_RANGE || d >= bd || sightBlocked(ae, fe)) continue;
        bd = d; best = f;
      }
      if (!best) { st.targetId = null; continue; }
      face(a, best.position.x - a.position.x, best.position.z - a.position.z);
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
