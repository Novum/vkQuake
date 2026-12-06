// The navigation showcase (map ecschase): every marker the level has is made
// an agent that goes after the player. The engine moves entities that have a
// NavAgent component; game code only says who goes where, and how.

component NavAgent { entity target; vector goal; float speed; float reach; float lift; float radius; float state; }

entity quarry;
float looked;

// Each marker once: after this it has a NavAgent and is no longer given here.
system enlist(entity e) with Marker without NavAgent {
    // A box of its own: 16 to 64 wide and as tall as it is wide to twice
    // that, so from 16 x 16 x 16 to 64 x 64 x 128. Most are small. 8192 of
    // middling width would need more floor than the hall has, so widths lean
    // to the narrow end: about one in twenty is over 40 wide, and one in two
    // hundred over 60. The engine draws a marker as the box its entity has.
    float lean = random();
    lean = lean * lean;
    lean = lean * lean;
    lean = lean * lean;
    lean = lean * lean;
    float width = 16 + 48 * lean;
    float height = width * (1 + random());
    vector low;
    vector high;
    low_x = 0 - width * 0.5;
    low_y = 0 - width * 0.5;
    low_z = 0;
    high_x = width * 0.5;
    high_y = width * 0.5;
    high_z = height;
    setsize(e, low, high);

    ecs_add(e, NavAgent);
    // Until there is a player to chase, the far corner of the hall.
    e->NavAgent.goal = '1408 -1024 0';
    // The wide ones are slower: a 64 goes at five eighths of a 16's pace.
    e->NavAgent.speed = (90 + random() * 130) * (0.5 + 8 / width);
    // Near enough is all but touching. Few get that near: the rest close up
    // behind those who have, and wait (state 4) until there is room.
    e->NavAgent.reach = width * 0.5 + 20 + random() * 20;
    // Its origin is at its feet.
    e->NavAgent.lift = 0;
    // Room for itself among the others: they keep out of each other, go
    // round whoever stands, and so arrive as a crowd and not as a heap.
    e->NavAgent.radius = width * 0.5;
    e->NavAgent.state = 3;
}

system place(entity e, float now) with NavAgent {
    // The player joins after the level has started: look once a tick until
    // there is one, then send everyone after it.
    if (e->NavAgent.target == world) {
        if (quarry == world && looked != now) {
            looked = now;
            quarry = find(world, classname, "player");
        }
        if (quarry != world) { e->NavAgent.target = quarry; }
    }
    // Markers standing on no floor are put somewhere else, until they stand
    // on one: the engine reports each agent's state every tick (3: off the
    // floors).
    if (e->NavAgent.state == 3) {
        vector spot;
        spot_x = -1500 + random() * 3000;
        spot_y = -200 + random() * 1320;
        spot_z = 12;
        setorigin(e, spot);
    }
}
