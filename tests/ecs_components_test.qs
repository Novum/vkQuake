// Components for tests/smoke_ecs_systems.py: declared here, kept by the
// engine's ECS. What the systems did is read back with "edict" and
// "ecs_components <entity>".

component Spin { float turns; vector axis; entity partner; bool east; vector home; }
component Tag { }
component Keep { }
component Seed { float generation; }

float seeded;

// Each marker once: a marker that has Spin is no longer given to this.
system setup(entity e) with RippleMarker without Spin {
    e.frags = ecs_has(e, Spin) + 10 * ecs_has(e, Tag);
    ecs_add(e, Spin);
    e.frags = e.frags + 100 * ecs_has(e, Spin) + 1000 * (e->Spin.turns == 0);
    e->Spin.axis = '1 2 3';
    e->Spin.home = '4 5 6';
    e->Spin.partner = e;
    e->Spin.turns = 10;
    if (e.origin_x > 0) {
        ecs_add(e, Tag);
        e->Spin.east = true;
    }
    if (e.origin_x < 0) { ecs_add(e, Keep); }
    if (!seeded) {
        seeded = 1;
        entity first = spawn();
        first.classname = "seedling";
        ecs_add(first, Seed);
    }
}

system spin(entity e, float t) with Spin {
    e->Spin.turns += 1;
    e->Spin.axis_y -= 0.5;
    e->Spin.axis_z = t;
    e.health = e->Spin.turns;
    e.max_health = (e->Spin.partner == e);
    e.view_ofs = e->Spin.home;      // a whole vector, read and written as one
}

// Tagged markers count here until their twentieth turn, and there after.
system tagged(entity e) with Spin, Tag { e.armorvalue = e.armorvalue + 1; }
system untagged(entity e) with Spin without Tag { e.armortype = e.armortype + 1; }
system untag(entity e) with Tag {
    if (e->Spin.turns >= 20) { ecs_remove(e, Tag); }
}

// A line of seedlings: each spawns the next, up to the fourth generation.
// The second is removed once it has a successor, in its own call.
system grow(entity e) with Seed {
    if (e->Seed.generation < 4 && !e.frags) {
        entity child = spawn();
        child.classname = "seedling";
        ecs_add(child, Seed);
        child->Seed.generation = e->Seed.generation + 1;
        e.frags = 1;
    }
    if (e->Seed.generation == 2 && e.frags) { remove(e); }
}

// How many seedlings there were in the last whole tick, and the eldest of
// them, written on every marker.
float census_time, census_alive, census_top, last_alive, last_top;
system census(entity e, float t) with Seed {
    if (t != census_time) {
        last_alive = census_alive; last_top = census_top;
        census_time = t; census_alive = 0; census_top = 0;
    }
    census_alive = census_alive + 1;
    if (e->Seed.generation > census_top) { census_top = e->Seed.generation; }
}
system report(entity e) with RippleMarker {
    e.ammo_shells = last_alive;
    e.ammo_nails = last_top;
}
