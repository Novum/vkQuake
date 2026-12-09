// The engine's node components are components like a script's own: the map's
// node document (maps/<map>.nodes.json) gives them to its entities, and a
// script names them without declaring them. See docs/quiverscript.md.
component Creak { float swung; }

// Every grabbable node of the map that has been given its body: how far it
// has turned from where it was placed.
system creak(entity e, float t) with NodeInteractable, NodeJoint, NodeBody, NodeTransform {
    if (e->NodeBody.state != 1) { return; }
    if (!ecs_has(e, Creak)) { ecs_add(e, Creak); }
    e->Creak.swung = vlen(e.angles - e->NodeTransform.angles);
}

// A crate the map does not have, made grabbable by its components alone:
// it slides along x.
void quiver_map_start() {
    entity crate = spawn();
    setorigin(crate, '512 0 64');
    ecs_add(crate, NodeInteractable);
    crate->NodeInteractable.kind = "grab";
    ecs_add(crate, NodeJoint);
    crate->NodeJoint.joint = 1;
    crate->NodeJoint.axis = '1 0 0';
}
