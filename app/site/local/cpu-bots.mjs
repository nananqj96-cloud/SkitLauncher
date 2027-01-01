// CPU Bots (SkitLauncher mod): bot-vs-bot combat for 5v5-style scenarios.
//
// Allied bots (spawnerId "cpu-ally-*") push with the player using ordinary path
// behaviour and fight the enemy bots here. Enemy bots (spawnerId "cpu-enemy-*")
// keep the built-in shooter behaviour against the player, and additionally
// fight allied bots through this module. Team is derived from the spawner id
// so no custom fields have to survive scenario save/load.
//
// Called once per simulation tick from the game bundle, right beside the
// auto-trades hook. Damage uses the game's own weapon damage table.
const HEAD_H = 1.62; // head centre height above position+offset (matches eye height)
const MAX_RANGE = 70;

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

export function cpuBotsTick({ actors, templates, tick, now, sightBlocked, damageFn, healthOf, events }) {
  const allies = [], enemies = [];
  for (const a of actors) {
    const t = teamOf(a);
    if (t === "ally") allies.push(a);
    else if (t === "enemy") enemies.push(a);
  }
  if (!allies.length || !enemies.length) return;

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

  fight(allies, enemies); // allies fight enemies (never the player)
  fight(enemies, allies); // enemies fight allies (their player shots stay built-in)
}
