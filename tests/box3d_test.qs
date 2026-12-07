// Things Box3D moves, for tests/smoke_box3d.py. A crate falls to the floor
// in the map's own time; then a box is flown at its side, and stopped there,
// and a shot is fired along it, and meets its side. Where the shot met it is
// left as an entity of its own, for the test to read.

void box3d_shoot() {
    // Above the flyer, which is stopped against the crate, and below the
    // crate's top. Not past monsters only: a crate is not drawn of brushes
    // in the map's hulls.
    traceline('-300 -8 28', '300 -8 28', FALSE, self);
    entity mark = spawn();
    mark.classname = "box3d_shot";
    setorigin(mark, trace_endpos);
    remove(self);
}

void box3d_fly() {
    entity e = spawn();
    e.classname = "box3d_flyer";
    e.solid = SOLID_BBOX;
    e.movetype = MOVETYPE_FLY;
    setsize(e, '-16 -16 -8', '16 16 8');
    setorigin(e, '-300 0 16');
    e.velocity = '150 0 0';
    self.think = box3d_shoot;
    self.nextthink = time + 3;
}

// The map has one of these in it.
void box3d_test() {
    self.think = box3d_fly;
    self.nextthink = time + 1.5;
}
