/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Navigation as the server offers it: the map's walkable floors, and a system
 * that moves every entity whose game code gave it a NavAgent component.
 * Include after quakedef.h. See docs/navigation.md. */
#ifndef QUIVER_SV_NAV_H
#define QUIVER_SV_NAV_H

/* What game code declares to have agents moved for it:
 *
 *   component NavAgent { entity target; vector goal; float speed; float reach; float lift; float radius; float state; }
 *
 * target: an entity to go to, or world to go to `goal`. goal: a place on a
 * floor; with a target it is where the target last was over a floor, no more
 * than a jump above it. speed: units a
 * second. reach: how near the goal is near enough. lift: how far the
 * entity's origin is above the floor it stands on. radius: how much room the
 * agent takes among other agents: it stops short of those in its way, goes
 * round those that stand, and is pushed out of any it overlaps; zero for
 * none. state: written by the engine each tick, one of the values below. */
#define SV_NAV_COMPONENT "NavAgent"
#define SV_NAV_LAYOUT	 "evfffff"
enum
{
	SV_NAV_MOVING = 0,
	SV_NAV_ARRIVED = 1,
	SV_NAV_NO_ROUTE = 2, /* the goal stands on no floor, or no floor leads to it */
	SV_NAV_OFF_MESH = 3, /* the entity stands on no floor */
	SV_NAV_WAITING = 4	 /* on its way, and held up this tick by agents ahead of it */
};

void SV_Nav_Init (void); /* cvars and commands */
/* The map changed or the server stopped: forget the floors. */
void SV_Nav_Reset (void);
/* Once a server tick, after the game code's systems: move the agents. The
 * floors are built the first time an agent needs them. */
void SV_Nav_Tick (double frametime);

#endif
