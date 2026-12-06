// Agents after a target that is not standing on a floor (tests/smoke_ecs_chase.py):
// first in the air above one, as a player is at the top of a jump, then
// pressed against a wall, where the floors made for an agent do not reach.
// They go to where it last stood over a floor.

component NavAgent { entity target; vector goal; float speed; float reach; float lift; float radius; float state; }

entity quarry;

system enlist(entity e) with Marker without NavAgent {
    if (quarry == world) {
        quarry = spawn();
        // 45 above the floor of the hall's far corner.
        setorigin(quarry, '1408 -1024 45');
    }
    ecs_add(e, NavAgent);
    e->NavAgent.target = quarry;
    // Somewhere no agent should be sent: the middle of a pillar.
    e->NavAgent.goal = '-496 -496 0';
    e->NavAgent.speed = 200;
    e->NavAgent.reach = 200;
    e->NavAgent.lift = 0;
    e->NavAgent.radius = 0;
    e->NavAgent.state = 3;
}

system place(entity e, float now) with NavAgent {
    // Later the target is against the hall's east wall, 6 units from it, and
    // later still far above any floor.
    if (now > 24 && quarry.origin_z == 45) { setorigin(quarry, '1530 -900 0'); }
    if (now > 40 && quarry.origin_z == 0) { setorigin(quarry, '1408 -1024 300'); }
    if (e->NavAgent.state == 3) {
        vector spot;
        spot_x = -1500 + random() * 3000;
        spot_y = -200 + random() * 1320;
        spot_z = 4;
        setorigin(e, spot);
    }
}
