// Systems for tests/smoke_ecs_systems.py. What they did is read back from
// ordinary entity fields with the console's "edict" command.

// Every marker, every tick: counts its own calls, and records what it was
// given.
system counter(entity e, float t) with RippleMarker {
    e.health = e.health + 1;
    e.frags = t;
    e.max_health = 0;
    if (self == e && time == t && other == world)
        e.max_health = 1;
}

// Every marker has both components, so this one has no entities at all.
system refused(entity e) with RippleMarker without StressMarker {
    e.armorvalue = 99;
}

// Nothing provides this component: the system waits and is never run.
system waiting(entity e) with RippleMarker, NoSuchComponent {
    e.armorvalue = 77;
}

// Registered after counter, so it sees this tick's count. One parameter.
system follower(entity e) with StressMarker, RippleMarker {
    e.armortype = e.health;
    e.ammo_shells = e.ammo_shells + 2;
}
