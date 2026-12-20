// Minimal server game code for the headless physics tests.
void(vector angles) makevectors = #1;
void(entity e, vector pos) setorigin = #2;
void(entity e, vector low, vector high) setsize = #4;
float(float yaw, float distance) walkmove = #32;
void(entity e) remove = #15;
void() test_hook = #99;

float actions;
float blocks;
float steps;
float relinks;
float FL_ONGROUND = 512;

void() main = {};
void() StartFrame = {};
void() PlayerPreThink = {};
void() PlayerPostThink = {};
void() ClientKill = {};
void() ClientConnect = {};
void() PutClientInServer = {};
void() ClientDisconnect = {};
void() SetNewParms = {};
void() SetChangeParms = {};
void() callback = { test_hook(); };

void() release_floor =
{
	self.flags = self.flags - (self.flags & FL_ONGROUND);
	actions = actions + 1;
};

// A normal jump leaves groundentity stale.
void() jump =
{
	if (!(self.flags & FL_ONGROUND))
		return;
	release_floor();
	self.velocity_z = self.velocity_z + 270;
};

// #1077 The hammer fires from a scheduled think after PlayerPreThink.
void() bonk =
{
	if (!(self.flags & FL_ONGROUND))
		return;
	release_floor();
	self.groundentity = world;
	self.velocity_z = 598.6665;
};

void() pounce =
{
	if (!walkmove(0, 24))
		return;
	steps = steps + 1;
	if (self.enemy == world || self.enemy.origin_x <= self.origin_x)
		return;
	release_floor();
	self.velocity = '300 0 250';
};

void() crush =
{
	blocks = blocks + 1;
	other.health = other.health - 100;
};

void() relocate =
{
	setorigin(self, self.origin + '0 0 12');
	actions = actions + 1;
};

// Shift the same hull as relocate without changing the origin.
void() raise_bounds =
{
	setsize(self, self.mins + '0 0 12', self.maxs + '0 0 12');
	actions = actions + 1;
};

void() drop =
{
	release_floor();
	self.velocity_z = 0;
};

void() launch =
{
	release_floor();
	self.velocity_z = 600;
};

void() toss =
{
	launch();
	self.movetype = 6; // MOVETYPE_TOSS
	self.nextthink = time; // a second dispatch must not think again
};

void() reassign =
{
	self.groundentity = world;
	self.velocity_z = 600;
	actions = actions + 1;
};

// An item can decline a touch without becoming non-solid.
void() medkit =
{
	actions = actions + 1;
	if (other.health >= 50)
		return;
	other.health = 50;
	remove(self);
};

// A trigger can wake a monster and start a dormant train in the same tick.
void() activate =
{
	self.enemy.nextthink = time;
	self.goalentity.nextthink = self.goalentity.ltime + 0.01;
	actions = actions + 1;
	remove(self);
};

void() remove_other =
{
	remove(other);
	actions = actions + 1;
};

void() bot_step =
{
	if (walkmove(0, 10))
		steps = steps + 1;
};

// A touch can change a rider that the pusher has not moved yet.
void() move_rider =
{
	if (other != self.goalentity)
		return;
	setorigin(self.enemy, self.enemy.origin + self.movedir);
	actions = actions + 1;
};

void() resize_rider =
{
	if (other != self.goalentity)
		return;
	setsize(self.enemy, self.enemy.mins + '0 0 12', self.enemy.maxs);
	actions = actions + 1;
};

void() launch_rider =
{
	self.enemy.flags = 0;
	self.enemy.velocity_z = 600;
	actions = actions + 1;
};

void() remove_rider =
{
	remove(self.enemy);
	actions = actions + 1;
};

// Let the test inspect rollback before the blocked callback changes state.
void() reverse_lift =
{
	test_hook();
	if (other != self.goalentity)
		remove(other);
	self.goalentity.flags = 0;
	self.goalentity.velocity_z = 600;
	self.goalentity.movetype = 6;
	self.goalentity.nextthink = time;
	self.velocity_z = -100;
};

void() animate =
{
	self.frame = self.frame + 1;
	self.nextthink = time + 0.05;
	actions = actions + 1;
};

// Scripted movement can keep a distant groundentity for its own purposes.
void() oscillate =
{
	local vector pos;
	actions = actions + 1;
	makevectors('0 5.729578 0' * actions);
	pos = self.origin;
	pos_z = 216 + 8 * v_forward_x;
	setorigin(self, pos);
	self.nextthink = time + frametime;
};

// Follow the test's path corners using the pusher's own clock.
void() next_corner =
{
	local entity corner;
	corner = self.goalentity;
	self.velocity = corner.movedir;
	self.nextthink = self.ltime + corner.ltime;
	self.goalentity = corner.goalentity;
	actions = actions + 1;
};

void() relink =
{
	while (relinks > 0)
	{
		setorigin(self, self.origin);
		relinks = relinks - 1;
	}
};

void() join_section =
{
	setorigin(self.goalentity, '256 0 0');
};

void() reverse_rear =
{
	test_hook();
	self.goalentity.velocity_x = -200;
};

// Changing velocity does not relink the brush.
void() start_section =
{
	self.groundentity.velocity = self.goalentity.velocity;
};

void() freeze_player =
{
	self.movetype = 0; // MOVETYPE_NONE
	actions = actions + 1;
};
