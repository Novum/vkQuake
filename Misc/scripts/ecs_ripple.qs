// A system: run by the engine once each server physics tick for every entity
// that has the engine's RippleMarker component.
system ripple(entity target, float tick_time) with RippleMarker {
    vector position = target.origin;
    float radius = sqrt(position_x * position_x + position_y * position_y);
    position_z = 160.0 + 24.0 * sin(tick_time * 2.0943951023931953 - radius * 0.02454369260617026);
    setorigin(target, position);
}
