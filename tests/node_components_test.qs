// The engine's node components seen from a script: smoke_node_ecs.py.
// NodeInteractable, NodeJoint and NodeBody are not declared here: a script
// names them and has them, fields and all.

// Every entity with the components a grab asks for: from the map's node
// document, or given them below.
system jointed(entity e, float t) with NodeInteractable, NodeJoint {
    e.health = 10 + e->NodeJoint.joint;
    e.armorvalue = e->NodeJoint.axis_z;
    e.netname = e->NodeInteractable.kind;
    if (ecs_has(e, NodeBody)) { e.frags = 1 + e->NodeBody.state; }
}

// Not grabbable: a joint without an Interactable.
system loose(entity e) with NodeJoint without NodeInteractable {
    e.ammo_nails = e.ammo_nails + 1;
}

// A thing the map does not have, made grabbable by its components alone.
void quiver_map_start() {
    entity crate = spawn();
    crate.classname = "script_crate";
    setorigin(crate, '512 0 64');
    ecs_add(crate, NodeInteractable);
    crate->NodeInteractable.kind = "grab";
    ecs_add(crate, NodeJoint);
    crate->NodeJoint.joint = 1;
    crate->NodeJoint.axis = '1 0 0';
}
