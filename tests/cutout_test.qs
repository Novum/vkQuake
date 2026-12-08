// Shots and boxes at fences with holes, for tests/smoke_cutout.py. Each
// fence's texture, {grate, repeats every 64 units: a strand 16 units wide
// along y from y = 0, and one along z from z = 48 to 64; the rest of each
// repeat is a hole. A shot through a hole goes on; one at a strand stops on
// it. A box goes through a hole it fits in, and is stopped by a strand that
// is anywhere in its outline.

component ExactBox { float on; }

// Where a shot from `from` to `to` stopped, left as an entity of its own:
// its origin, and in its health how far along it got. Not traced past
// `world`: Quake leaves out everything whose owner is the one passed, and
// world owns the func_wall.
void shot(string name, vector from, vector to) {
    traceline(from, to, FALSE, self);
    entity mark = spawn();
    mark.classname = name;
    setorigin(mark, trace_endpos);
    mark.health = trace_fraction;
    mark.armorvalue = trace_startsolid;
}

// A box flown from `at` at `speed`. Flyers are triggers, so that they pass
// one another; they are still moved against the map and its brush models.
void flyer(string name, vector at, float top, float exact, vector speed) {
    entity e = spawn();
    e.classname = name;
    e.solid = SOLID_TRIGGER;
    e.movetype = MOVETYPE_FLY;
    e.maxs = '16 16 6';
    e.maxs_z = top;
    setsize(e, '-16 -16 -24', e.maxs);
    setorigin(e, at);
    e.velocity = speed;
    if (exact) ecs_add(e, ExactBox);
}

void cutout_fly() {
    // The world's fence (a func_detail_fence) is from x = 0 to 4, across
    // the room. A world brush fence panel is from x = 150 to 154, y = 64 to
    // 128. The func_wall's fence is from x = 300 to 316, its texture on the
    // face that looks to -x only, the rest skip: it is drawn from that side.
    shot("shot_hole", '-100 40 24', '100 40 24');
    shot("shot_strand_y", '-100 8 24', '100 8 24');
    shot("shot_strand_z", '-100 40 56', '100 40 56');
    shot("shot_back_hole", '100 40 24', '-100 40 24');
    shot("shot_back_strand", '100 8 24', '-100 8 24');
    // Down through a hole, steeply enough to come to the floor inside the
    // fence's thickness: the floor stops it.
    shot("shot_floor", '-10 40 12', '10 40 -8');
    shot("shot_panel_hole", '100 104 24', '200 104 24');
    shot("shot_panel_strand", '100 72 24', '200 72 24');
    shot("shot_wall_hole", '250 40 24', '350 40 24');
    shot("shot_wall_strand", '250 8 24', '350 8 24');
    // From behind, the func_wall's fence is not drawn: nothing to hit.
    shot("shot_wall_behind", '350 8 24', '250 8 24');
    // A shot that does not move, inside the fence where it has a hole.
    shot("shot_still", '2 40 24', '2 40 24');
    // Down at the grate prop on the floor, which Box3D moves: at its hole and
    // at its strand.
    shot("shot_prop_hole", '-80 -360 40', '-80 -360 -8');
    shot("shot_prop_strand", '-56 -360 40', '-56 -360 -8');

    // Boxes 32 wide and 30 tall, their feet half a unit off the floor.
    flyer("box_hole", '-120 104 24.5', 6, 1, '150 0 0');
    flyer("box_strand_y", '-120 8 24.5', 6, 1, '150 0 0');
    flyer("box_strand_z", '-120 -24 44', 6, 1, '150 0 0');
    flyer("box_hole_hull", '-120 -88 24.5', 6, 0, '150 0 0');
    flyer("box_strand_hull", '-120 72 24.5', 6, 0, '150 0 0');
    // 60 tall: up into the strand along z.
    flyer("box_tall", '-120 -152 24.5', 36, 1, '150 0 0');
    // From behind the func_wall's fence, at a hole and at a strand.
    flyer("box_back_hole", '420 -216 24.5', 6, 1, '-150 0 0');
    flyer("box_back_strand", '420 -248 24.5', 6, 1, '-150 0 0');
    // Begun inside the world's fence, where it has a hole.
    flyer("box_inside", '2 -280 24.5', 6, 1, '150 0 0');
    flyer("box_inside_hull", '2 -344 24.5', 6, 0, '150 0 0');
    remove(self);
}

// The map has one of these in it.
void cutout_test() {
    self.think = cutout_fly;
    self.nextthink = time + 1;
}
