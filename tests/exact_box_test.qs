// Boxes flown at a low lintel, for tests/smoke_exact_box.py: an entity with
// the ExactBox component is moved as the box it is, and goes under what a
// box of the size the map was cut for is stopped by; but not through what
// the map has that is not drawn.

component ExactBox { float on; }

void flyer(string name, float y, float top, float exact, float back) {
    entity e = spawn();
    e.classname = name;
    e.solid = SOLID_BBOX;
    e.movetype = MOVETYPE_FLY;
    e.maxs = '16 16 6';
    e.maxs_z = top;
    setsize(e, '-16 -16 -24', e.maxs);
    // its feet half a unit off the floor
    e.origin = '-120 0 24.5';
    e.origin_x = -120 - back;
    e.origin_y = y;
    setorigin(e, e.origin);
    e.velocity = '150 0 0';
    if (exact) ecs_add(e, ExactBox);
}

// A player as thin as sv_player_width 24 makes it and as tall as
// sv_player_height 68: narrower than the hull the map was cut for, whose box
// reaches 8 further on the +x and +y sides, and taller.
void thin_tall(string name, vector at, float move, vector speed) {
    entity e = spawn();
    e.classname = name;
    e.solid = SOLID_BBOX;
    e.movetype = move;
    setsize(e, '-12 -12 -24', '12 12 44');
    setorigin(e, at);
    e.velocity = speed;
    ecs_add(e, ExactBox);
}

void exact_box_fly() {
    // The lintel's underside is 40 above the floor. A box 30 tall that is
    // moved as it is goes under and on to the far wall. The same box moved
    // as the map was cut for, 56 tall, is stopped at the lintel. One 44
    // tall that is moved as it is is too tall. And boxes 30 tall that are
    // moved as they are go under, and are stopped past it by a clip brush.
    flyer("flyer_exact", 96, 6, 1, 0);
    flyer("flyer_plain", 32, 6, 0, 0);
    flyer("flyer_tall", -32, 20, 1, 0);
    // Five of them, each set off a little further back than the last, so
    // that they come to the clip brush at different points in a tick's
    // step: one whose step would end just inside it must be stopped too.
    flyer("flyer_clip0", -96, 6, 1, 0);
    flyer("flyer_clip1", -160, 6, 1, 1.5);
    flyer("flyer_clip2", -224, 6, 1, 3);
    flyer("flyer_clip3", -288, 6, 1, 4.5);
    flyer("flyer_clip4", -352, 6, 1, 6);
    // A thin, tall box flown at the far wall goes up to it, not 8 short. One
    // flown at the clip brush is still stopped by it. One dropped beside a
    // low ledge on its +x side, 1 unit off the ledge's face, falls to the
    // floor and does not stand on the ledge's edge in the air.
    thin_tall("thin_wall", '100 32 24.5', MOVETYPE_FLY, '150 0 0');
    thin_tall("thin_clip", '100 -192 24.5', MOVETYPE_FLY, '150 0 0');
    thin_tall("thin_ledge", '387 -340 70', MOVETYPE_TOSS, '0 0 0');
    remove(self);
}

// The map has one of these in it.
void exact_box_test() {
    self.think = exact_box_fly;
    self.nextthink = time + 1;
}
