// Monsters made and killed, for tests/smoke_ragdoll.py: the engine makes a
// ragdoll of a monster that dies, and of an entity given a Ragdoll component;
// and a body goes with a thing made of brushes that moves under it.

component Ragdoll { vector push; float state; }

entity driver;
entity victim;
entity puppet;
entity rider;
entity lift;
float stage;

system run(entity e, float now) with RippleMarker {
    if (stage == 0) {
        stage = 1;
        driver = e;
        // A soldier in the middle of the arena, another to be a ragdoll
        // while it lives, and a third to die where a lift will come up.
        entity old = self;
        victim = spawn();
        setorigin(victim, '0 0 40');
        self = victim;
        monster_army();
        puppet = spawn();
        setorigin(puppet, '200 100 40');
        self = puppet;
        monster_army();
        rider = spawn();
        setorigin(rider, '-300 0 40');
        self = rider;
        monster_army();
        self = old;
        // The lift is made of crates of explosives, which are made of
        // brushes: each 32 by 32 and 64 tall, its corner at its origin.
        precache_model("maps/b_explob.bsp");
    }
    if (e != driver) return;
    if (stage == 1 && now > 1.5) {
        stage = 2;
        // Killed by a blow from the marker's side, 20 beyond what it took.
        victim.enemy = e;
        victim.health = 5;
        T_Damage(victim, e, e, 25);
        ecs_add(puppet, Ragdoll);
        puppet->Ragdoll.push = '0 300 200';
        // Killed by nothing that is anywhere: it falls where it stood.
        rider.health = 5;
        T_Damage(rider, world, world, 25);
    }
    if (stage == 2 && now > 10) {
        stage = 3;
        // The lift, sunk in the floor under where the body lies: three
        // crates by three, wider than the body is long.
        float column = 0;
        while (column < 3) {
            float row = 0;
            while (row < 3) {
                entity crate = spawn();
                crate.solid = SOLID_BSP;
                crate.movetype = MOVETYPE_PUSH;
                setmodel(crate, "maps/b_explob.bsp");
                crate.origin_x = rider.origin_x - 48 + column * 32;
                crate.origin_y = rider.origin_y - 48 + row * 32;
                crate.origin_z = -64;
                setorigin(crate, crate.origin);
                crate.chain = lift;
                lift = crate;
                row = row + 1;
            }
            column = column + 1;
        }
    }
    if (stage == 3) {
        // It comes up 96 units in under two and a half seconds, stays, and
        // from 14.5 seconds goes most of the way down again, 72 units at
        // 150 a second: as fast as a lift goes.
        float top = (now - 10) * 40;
        if (top > 96) top = 96;
        if (now > 14.5) {
            top = 96 - (now - 14.5) * 150;
            if (top < 24) top = 24;
        }
        entity each = lift;
        while (each) {
            each.origin_z = top - 64;
            setorigin(each, each.origin);
            each = each.chain;
        }
        if (now > 17.5) {
            stage = 4;
            // And is gone from under what lay on it.
            each = lift;
            while (each) {
                entity next = each.chain;
                remove(each);
                each = next;
            }
        }
    }
    if (stage == 4 && now > 21) {
        stage = 5;
        // The living one is given back to its animation.
        ecs_remove(puppet, Ragdoll);
    }
}
