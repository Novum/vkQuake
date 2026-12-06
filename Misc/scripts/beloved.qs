// EVERYLOVE, a prototype: a flat at night and three people in it
// who each love the Quinn of the world they came from. What they say is in
// Misc/beloved/dialogue; this is what the game does about it. The map is
// Misc/maps/beloved.map. See docs/dialogue.md.
//
// A number written $name is one the game remembers: the dialogue files read
// and change the same numbers. "on name" is what happens when a file says
// "@ name", and when a talk begins or ends.

float next_arrival;
float was_pressed;
float name_shown_at;

// What the map calls a "beloved_person": who they are (netname), their
// dialogue file (message), their model (mdl), which is a character built from
// a .chr file, and the box they take up (pos1 to pos2). They stand and breathe
// until a line of their dialogue has them do something else.
void beloved_person() {
    precache_model(self.mdl);
    precache_sound("doors/drclos4.wav");
    precache_sound("misc/trigger1.wav");
    setmodel(self, self.mdl);
    setsize(self, self.pos1, self.pos2);
    self.solid = SOLID_SLIDEBOX;
    self.movetype = MOVETYPE_NONE;
    self.takedamage = DAMAGE_NO;
    character_tell(self, "idle");
}

// Words on a player's screen, and commands to it. A talk may be begun from the console with nobody playing: there is
// then nobody to show anything to.
void show(entity player, string words) {
    if (player.classname == "player") { centerprint(player, words); }
}
void order(entity player, string command) {
    if (player.classname == "player") { stuffcmd(player, command); }
}

void quiver_map_start() {
    // Three are here already. More are on their way.
    $arrivals = 3;
    next_arrival = 25;
}

// The flat by how far gone it is: its lights, and what is in its air.
void set_mood(entity player) {
    if ($corruption <= 0) { lightstyle(0, "m"); order(player, "fog 0\n"); }
    if ($corruption == 1) { lightstyle(0, "mmnmmommommnonmmonqnmmo"); order(player, "fog 0.015 0.08 0.02 0.04\n"); }
    if ($corruption == 2) { lightstyle(0, "kkjkkiikkjkkhkkjkkijk"); order(player, "fog 0.03 0.1 0.02 0.05\n"); }
    if ($corruption >= 3) { lightstyle(0, "ggfgghgffggegfg"); order(player, "fog 0.05 0.12 0.02 0.06\n"); }
}

void quiver_map_tick(float now) {
    entity player = find(world, classname, "player");
    if (player == world) { return; }
    // Nobody is armed in this flat: there is no weapon in the hand, and fire is not fire.
    player.attack_finished = time + 1;
    player.weaponmodel = "";

    // They keep coming. Once there is nearly only room for one, they start to go.
    if ($ending == 0 && time > next_arrival) {
        if ($corruption >= 3) {
            $arrivals -= 3 + floor(random() * 5);
            if ($arrivals < 2) { $arrivals = 2; }
            next_arrival = time + 6;
        } else {
            $arrivals += 1 + floor(random() * 3);
            next_arrival = time + 14 + random() * 10;
        }
    }

    // The use key talks. While someone is talking the engine keeps the keys to itself; the key that ends a talk is
    // still down when it ends, and must come up before it can begin another.
    float pressed = player.button1;
    if (dialogue_active(player)) {
        was_pressed = true;
        return;
    }
    // Whoever is looked at from near enough is named, and use talks to them.
    makevectors(player.v_angle);
    vector eye = player.origin + player.view_ofs;
    traceline(eye, eye + v_forward * 120, false, player);
    entity seen = trace_ent;
    if (seen.classname == "beloved_person") {
        if (pressed && !was_pressed) {
            dialogue_start(player, seen, seen.message, "");
        } else if (time > name_shown_at) {
            centerprint(player, seen.netname);
            name_shown_at = time + 0.5;
        }
    }
    was_pressed = pressed;
}

// Whoever is spoken to turns to face the one who speaks to them.
on dialogue_start {
    if (other != world) {
        vector toward = self.origin - other.origin;
        other.angles_y = vectoyaw(toward);
    }
}

on dialogue_end {
    // Whoever was spoken to goes back to standing as they were. (If they have just been sent home there is no one to tell.)
    if (other != world && other.classname == "beloved_person") { character_tell(other, "idle neutral"); }
    // Once both of the two in plain sight have been met, the door down the hall is open. Nobody opened it.
    if ($met_wren && $met_corvin && !$door_open) {
        $door_open = 1;
        entity door = find(world, targetname, "bedroom_door");
        if (door != world) { setorigin(door, door.origin - '0 0 136'); }
        sound(self, CHAN_AUTO, "doors/drclos4.wav", 1, ATTN_NORM);
        show(self, "Down the hall, a door that was shut is open.");
    }
    if ($ending == 1) { show(self, "The flat is quiet. There is one mug on the counter.\n\nEnd of the prototype."); }
    if ($ending == 2) { show(self, "Now there is only room for us.\n\nEnd of the prototype."); }
}

// Something at the end of the hall was shown a kindness. Each time, the flat is a little less.
on corrupt {
    $corruption += 1;
    set_mood(self);
    sound(self, CHAN_AUTO, "misc/trigger1.wav", 0.6, ATTN_NORM);
    if ($corruption >= 3 && !$corvin_gone) {
        // The knight is not at his post. Nobody remembers a knight.
        $corvin_gone = 1;
        entity knight = find(world, message, "corvin");
        if (knight != world) { remove(knight); }
        $arrivals -= 40;
        if ($arrivals < 2) { $arrivals = 2; }
        next_arrival = time + 4;
    }
}

// The door is shut. Everyone goes home, the one who shut it among them.
on ending_home {
    $ending = 1;
    $corruption = 0;
    $arrivals = 0;
    set_mood(self);
    entity guest = find(world, classname, "beloved_person");
    while (guest != world) {
        entity following = find(guest, classname, "beloved_person");
        remove(guest);
        guest = following;
    }
}

// The door stays open, for the one guest there is room for.
on ending_stay {
    $ending = 2;
    $arrivals = 1;
    lightstyle(0, "b");
    order(self, "fog 0.08 0.1 0.01 0.03\n");
    entity guest = find(world, classname, "beloved_person");
    while (guest != world) {
        entity following = find(guest, classname, "beloved_person");
        if (guest.message != "yours") { remove(guest); }
        guest = following;
    }
}
