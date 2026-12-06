// For tests/smoke_persist.py: what a game keeps from level to level, and what it does not. It shows what its
// variables are through numbers of the story, which the console can read, and changes them when the console asks.
persist float visits = 10;
persist string word = "none";
persist vector spot;
persist bool seen;
float plain = 3;
persist component Purse { float coins; vector where; entity friend; }
component Hat { float size; }

void beloved_person() { remove(self); }

void quiver_map_start() {
    visits += 1;
    plain += 1;
}

void quiver_map_tick(float now) {
    if ($add_visits) { visits += $add_visits; $add_visits = 0; }
    if ($add_plain) { plain += $add_plain; $add_plain = 0; }
    if ($set_word) { word = "left*/right and more"; seen = true; $set_word = 0; }
    if ($set_spot) { spot = '1 2 3' * $set_spot; $set_spot = 0; }
    $see_visits = visits;
    $see_plain = plain;
    $see_spot = spot_x + spot_y * 10 + spot_z * 100;
    $see_seen = seen;
    $see_word = 0;
    if (word == "none") { $see_word = 1; }
    if (word == "left*/right and more") { $see_word = 2; }
    entity p = find(world, classname, "player");
    if (p == world) { return; }
    if ($give) {
        ecs_add(p, Purse);
        p->Purse.coins = $give;
        p->Purse.where = '4 5 6';
        p->Purse.friend = p;
        ecs_add(p, Hat);
        p->Hat.size = 7;
        $give = 0;
    }
    $see_coins = -1;
    $see_where = -1;
    $see_friend = -1;
    if (ecs_has(p, Purse)) {
        entity friend = p->Purse.friend;
        $see_coins = p->Purse.coins;
        $see_where = p->Purse.where_z;
        $see_friend = 0;
        if (friend == p) { $see_friend = 1; }
    }
    $see_hat = ecs_has(p, Hat);
}
