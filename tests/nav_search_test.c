/* Navigation graph and searches: the fixtures of Areafinder's own tests, in
 * Quake units (its unit squares are 64 wide here), plus steering round a
 * corner and the fast search against the plain one on random worlds. */
#include "nav_search.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint32_t Rect (nav_graph_t *g, float x0, float y0, float x1, float y1, const nav_masks_t *masks)
{
	const float v[4][3] = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
	return NavGraph_AddPolygon (g, v, 4, masks);
}

/* A Portal across the shared edge x = `x` of two squares in neighbouring Areas. */
static uint32_t Door (nav_graph_t *g, uint32_t from, uint32_t to, float x, bool both, double cost, const nav_masks_t *masks)
{
	const float span[2][3] = {{x, 0, 0}, {x, 64, 0}};
	return NavGraph_AddPortal (g, from, span, to, span, both, cost, masks);
}

static bool Near (double a, double b) { return fabs (a - b) < 1e-4; }
static bool At (const float p[3], float x, float y) { return fabsf (p[0] - x) < 1e-4f && fabsf (p[1] - y) < 1e-4f; }

static uint32_t random_state = 12345;
static uint32_t Random (uint32_t below)
{
	random_state = random_state * 1664525u + 1013904223u;
	return (random_state >> 8) % below;
}

static void TestGraph (void)
{
	nav_graph_t g;
	NavGraph_Init (&g, 1);
	const float square[4][3] = {{0, 0, 0}, {64, 0, 0}, {64, 64, 0}, {0, 64, 0}};
	/* A polygon needs an Area to belong to. */
	assert (NavGraph_AddPolygon (&g, square, 4, NULL) == NAV_NONE);
	assert (NavGraph_AddArea (&g, NULL) == 0);
	/* Clockwise input is stored counter-clockwise. */
	const float clockwise[4][3] = {{0, 0, 0}, {0, 64, 0}, {64, 64, 0}, {64, 0, 0}};
	assert (NavGraph_AddPolygon (&g, clockwise, 4, NULL) == 0);
	assert (g.vertices[0][0] == 64 && g.vertices[0][1] == 0 && g.vertices[1][0] == 64 && g.vertices[1][1] == 64 && g.polygons[0].normal[2] == 1 && g.polygons[0].centroid[0] == 32);
	/* Refused: a dent, no area, too few or too many corners, a bad number, a wall. */
	const float dent[5][3] = {{0, 0, 0}, {64, 0, 0}, {32, 16, 0}, {64, 64, 0}, {0, 64, 0}}, line[3][3] = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
	const float wall[4][3] = {{0, 0, 0}, {64, 0, 0}, {64, 0, 64}, {0, 0, 64}}, bad[3][3] = {{0, 0, 0}, {NAN, 0, 0}, {0, 1, 0}};
	float many[NAV_MAX_POLYGON_VERTICES + 1][3];
	for (int i = 0; i <= NAV_MAX_POLYGON_VERTICES; ++i)
	{
		many[i][0] = cosf ((float)i * 0.3f) * 100 - 1000; many[i][1] = sinf ((float)i * 0.3f) * 100; many[i][2] = 0;
	}
	assert (NavGraph_AddPolygon (&g, dent, 5, NULL) == NAV_NONE && NavGraph_AddPolygon (&g, line, 3, NULL) == NAV_NONE);
	assert (NavGraph_AddPolygon (&g, wall, 4, NULL) == NAV_NONE && NavGraph_AddPolygon (&g, bad, 3, NULL) == NAV_NONE);
	assert (NavGraph_AddPolygon (&g, square, 2, NULL) == NAV_NONE && NavGraph_AddPolygon (&g, many, NAV_MAX_POLYGON_VERTICES + 1, NULL) == NAV_NONE);
	assert (NavGraph_AddPolygon (&g, many, NAV_MAX_POLYGON_VERTICES, NULL) == 1 && g.polygon_count == 2);
	/* A ramp is a polygon; its normal leans. */
	const float ramp[4][3] = {{64, 0, 0}, {128, 0, 32}, {128, 64, 32}, {64, 64, 0}};
	assert (NavGraph_AddPolygon (&g, ramp, 4, NULL) == 2 && g.polygons[2].normal[2] > 0.8f && g.polygons[2].normal[0] < -0.4f);
	assert (NavGraph_AddArea (&g, NULL) == 1 && Rect (&g, 200, 0, 264, 64, NULL) == 3);
	/* Portals join different Areas at a real cost. */
	const float span[2][3] = {{128, 0, 32}, {128, 64, 32}}, far[2][3] = {{200, 0, 0}, {200, 64, 0}};
	assert (NavGraph_AddPortal (&g, 0, span, 2, span, true, 1, NULL) == NAV_NONE);
	assert (NavGraph_AddPortal (&g, 2, span, 3, far, true, -1, NULL) == NAV_NONE && NavGraph_AddPortal (&g, 2, span, 3, far, true, NAN, NULL) == NAV_NONE);
	assert (NavGraph_AddPortal (&g, 2, span, 9, far, true, 1, NULL) == NAV_NONE && NavGraph_AddPortal (&g, 2, span, 3, far, true, 1, NULL) == 0);
	/* Joining by hand needs one Area. */
	assert (!NavGraph_Connect (&g, 0, 3, span[0], span[1]) && !NavGraph_Connect (&g, 0, 0, span[0], span[1]));
	assert (NavGraph_Finish (&g, NULL) && g.finished && !NavGraph_Finish (&g, NULL) && g.largest_area == 3);
	/* The square and the ramp share the edge x = 64, found from the geometry. */
	assert (g.polygons[0].adjacency_count == 1 && g.adjacencies[g.polygons[0].adjacency_first].to == 2);
	assert (g.polygons[2].adjacency_count == 1 && g.adjacencies[g.polygons[2].adjacency_first].to == 0 && g.polygons[3].adjacency_count == 0);
	const nav_adjacency_t *edge = &g.adjacencies[g.polygons[0].adjacency_first];
	assert (At (edge->span[0], 64, 0) && At (edge->span[1], 64, 64));
	/* Edges that merely pass close to each other are not shared: here one
	 * crosses the square's lower edge at a slant, within half a unit of it for
	 * a unit and a half. */
	{
		nav_graph_t slanted;
		NavGraph_Init (&slanted, 0);
		const float below[3][3] = {{20, 0.4f, 0}, {18.5f, -0.4f, 0}, {40, -30, 0}};
		assert (NavGraph_AddArea (&slanted, NULL) == 0 && NavGraph_AddPolygon (&slanted, square, 4, NULL) == 0 && NavGraph_AddPolygon (&slanted, below, 3, NULL) == 1);
		assert (NavGraph_Finish (&slanted, NULL) && slanted.adjacency_count == 0);
		NavGraph_Free (&slanted);
	}
	/* Nothing is added to a finished graph. */
	assert (NavGraph_AddArea (&g, NULL) == NAV_NONE && Rect (&g, 0, 0, 1, 1, NULL) == NAV_NONE);
	/* Point location: inside, on an edge, beside, above and below. */
	const float inside[3] = {10, 10, 0}, edge_point[3] = {64, 30, 0}, beside[3] = {-2, 10, 0}, above[3] = {10, 10, 30}, on_ramp[3] = {96, 10, 16};
	assert (NavGraph_PolygonAt (&g, 0, inside) == 0 && NavGraph_PolygonAt (&g, 0, edge_point) == 0 && NavGraph_PolygonAt (&g, 0, beside) == NAV_NONE);
	assert (NavGraph_PolygonAt (&g, 0, above) == NAV_NONE && NavGraph_PolygonAt (&g, 0, on_ramp) == 2 && NavGraph_PolygonAt (&g, 1, inside) == NAV_NONE);
	g.polygons[0].enabled = false;
	assert (NavGraph_PolygonAt (&g, 0, inside) == NAV_NONE && NavGraph_PolygonAt (&g, 7, inside) == NAV_NONE);
	NavGraph_Free (&g);
}

static void TestPolicy (void)
{
	nav_graph_t g;
	NavGraph_Init (&g, 2);
	nav_policy_t policy;
	NavPolicy_Init (&policy);
	nav_masks_t masks = {0};
	assert (NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	/* A capability the element asks for and the agent lacks. */
	masks.capabilities[1] = 4;
	assert (!NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	policy.capabilities[1] = 6;
	assert (NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	/* Per kind: all of these, one of those, none of the others. */
	policy.predicate[NAV_POLYGON].required_all[0] = 3;
	assert (!NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks) && NavPolicy_CanTraverse (&g, &policy, NAV_PORTAL, &masks));
	masks.semantics[0] = 1; assert (!NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	masks.semantics[0] = 3; assert (NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	policy.predicate[NAV_POLYGON].required_any[1] = 0x30;
	assert (!NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	masks.semantics[1] = 0x20; assert (NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	policy.predicate[NAV_POLYGON].forbidden_any[0] = 8;
	masks.semantics[0] = 11; assert (!NavPolicy_CanTraverse (&g, &policy, NAV_POLYGON, &masks));
	/* Costs: multipliers multiply, penalties add, for the bits an element has. */
	assert (NavPolicy_AddRule (&policy, 0, 4, 0.25) && NavPolicy_AddRule (&policy, 1, 0.5, 1) && NavPolicy_AddRule (&policy, 70, 3, 2));
	assert (!NavPolicy_AddRule (&policy, 0, -1, 0) && !NavPolicy_AddRule (&policy, 0, 1, NAN) && !NavPolicy_AddRule (&policy, 256, 1, 0));
	assert (NavPolicy_Multiplier (&policy, &masks) == 2 && NavPolicy_Penalty (&policy, &masks) == 1.25);
	masks.semantics[1] |= 1u << 6;
	assert (NavPolicy_Multiplier (&policy, &masks) == 6 && NavPolicy_Penalty (&policy, &masks) == 3.25);
	nav_masks_t plain = {0};
	assert (NavPolicy_Multiplier (&policy, &plain) == 1 && NavPolicy_Penalty (&policy, &plain) == 0);
	for (uint32_t i = policy.rule_count; i < NAV_MAX_RULES; ++i) assert (NavPolicy_AddRule (&policy, 5, 1, 0));
	assert (!NavPolicy_AddRule (&policy, 5, 1, 0));
}

static void TestPaths (void)
{
	nav_search_t *s = NavSearch_Create ();
	nav_path_t path;
	NavPath_Init (&path);
	nav_policy_t policy;
	NavPolicy_Init (&policy);
	nav_graph_t g;

	/* One Area, one polygon. */
	NavGraph_Init (&g, 1);
	assert (NavGraph_AddArea (&g, NULL) == 0 && Rect (&g, 0, 0, 64, 64, NULL) == 0);
	nav_location_t start = {0, {16, 16, 0}}, goal = {0, {48, 48, 0}};
	/* An unfinished graph is not searched. */
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FAILED);
	assert (NavGraph_Finish (&g, NULL));
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.status == NAV_PATH_FOUND);
	assert (path.segment_count == 1 && path.transition_count == 0 && path.polygon_count == 1 && path.crossing_count == 0 && path.target_count == 1);
	assert (Near (path.cost, sqrt (2048)) && At (path.targets[0], 48, 48) && path.segments[0].area == 0 && Near (path.segments[0].cost, path.cost));
	nav_location_t nowhere = {0, {100, 16, 0}}, no_area = {3, {16, 16, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &nowhere, &goal, &path) == NAV_PATH_LOCATION_NOT_FOUND && path.segment_count == 0);
	assert (NavSearch_FindPath (s, &g, &policy, &start, &no_area, &path) == NAV_PATH_LOCATION_NOT_FOUND);
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, NULL) == NAV_PATH_FAILED && NavSearch_FindPath (NULL, &g, &policy, &start, &goal, &path) == NAV_PATH_FAILED);
	NavGraph_Free (&g);

	/* One Area, two polygons: centre to centre, one shared edge. */
	NavGraph_Init (&g, 1);
	assert (NavGraph_AddArea (&g, NULL) == 0 && Rect (&g, 0, 0, 64, 64, NULL) == 0 && Rect (&g, 64, 0, 128, 64, NULL) == 1 && NavGraph_Finish (&g, NULL));
	start = (nav_location_t){0, {16, 32, 0}}; goal = (nav_location_t){0, {112, 32, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	assert (Near (path.cost, 16 + 64 + 16) && path.polygon_count == 2 && path.polygons[0] == 0 && path.polygons[1] == 1);
	/* Walking east, north is on the left. */
	assert (path.crossing_count == 1 && At (path.crossings[0].left, 64, 64) && At (path.crossings[0].right, 64, 0));
	assert (path.target_count == 1 && At (path.targets[0], 112, 32));
	/* And back: the sides swap. */
	assert (NavSearch_FindPath (s, &g, &policy, &goal, &start, &path) == NAV_PATH_FOUND && At (path.crossings[0].left, 64, 0) && At (path.crossings[0].right, 64, 64));
	g.adjacencies[g.polygons[0].adjacency_first].enabled = false;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_NO_LOCAL_ROUTE);
	assert (NavSearch_FindPath (s, &g, &policy, &goal, &start, &path) == NAV_PATH_FOUND);
	NavGraph_Free (&g);

	/* Three Areas in a row with one-way doors: A to C goes through B, C to A does not go. */
	NavGraph_Init (&g, 1);
	uint32_t squares[3];
	for (int i = 0; i < 3; ++i) { assert (NavGraph_AddArea (&g, NULL) == (uint32_t)i); squares[i] = Rect (&g, 64.0f * i, 0, 64.0f * i + 64, 64, NULL); }
	assert (Door (&g, squares[0], squares[1], 64, false, 1, NULL) == 0 && Door (&g, squares[1], squares[2], 128, false, 1, NULL) == 1 && NavGraph_Finish (&g, NULL));
	start = (nav_location_t){0, {16, 32, 0}}; goal = (nav_location_t){2, {176, 32, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	assert (path.segment_count == 3 && path.transition_count == 2 && path.transitions[0].portal == 0 && path.transitions[1].portal == 1);
	assert (path.segments[0].area == 0 && path.segments[1].area == 1 && path.segments[2].area == 2 && !path.transitions[0].reverse);
	assert (Near (path.cost, 48 + 1 + 64 + 1 + 48) && Near (path.segments[1].cost, 64) && Near (path.transitions[1].cost, 1));
	/* Each segment steers at the door it leaves by. */
	assert (path.target_count == 3 && At (path.targets[0], 64, 32) && At (path.targets[1], 128, 32) && At (path.targets[2], 176, 32));
	assert (At (path.transitions[0].entry, 64, 32) && At (path.transitions[0].exit, 64, 32));
	assert (NavSearch_FindPath (s, &g, &policy, &goal, &start, &path) == NAV_PATH_NO_GLOBAL_ROUTE && path.segment_count == 0);
	/* A closed door, then one the agent may not use. */
	g.portals[1].enabled = false;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_NO_GLOBAL_ROUTE);
	g.portals[1].enabled = true; g.portals[1].masks.capabilities[0] = 1;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_NO_GLOBAL_ROUTE);
	policy.capabilities[0] = 1;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	NavPolicy_Init (&policy);
	NavGraph_Free (&g);

	/* Two equal doors from A to B: the first is taken. Two-way doors go back. */
	NavGraph_Init (&g, 1);
	for (int i = 0; i < 3; ++i) { assert (NavGraph_AddArea (&g, NULL) == (uint32_t)i); squares[i] = Rect (&g, 64.0f * i, 0, 64.0f * i + 64, 64, NULL); }
	assert (Door (&g, squares[0], squares[1], 64, true, 2, NULL) == 0 && Door (&g, squares[0], squares[1], 64, true, 2, NULL) == 1);
	assert (Door (&g, squares[1], squares[2], 128, true, 3, NULL) == 2 && NavGraph_Finish (&g, NULL));
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && Near (path.cost, 48 + 2 + 64 + 3 + 48));
	assert (path.transitions[0].portal == 0 && path.transitions[1].portal == 2);
	double sum = 0;
	for (uint32_t i = 0; i < path.segment_count; ++i) sum += path.segments[i].cost;
	for (uint32_t i = 0; i < path.transition_count; ++i) sum += path.transitions[i].cost;
	assert (Near (sum, path.cost));
	assert (NavSearch_FindPath (s, &g, &policy, &goal, &start, &path) == NAV_PATH_FOUND && path.transitions[0].portal == 2 && path.transitions[0].reverse);
	assert (path.transitions[1].portal == 0 && path.transitions[1].reverse && Near (path.cost, 48 + 3 + 64 + 2 + 48));
	/* A costly door rule makes the second door the cheaper one. */
	g.portals[0].masks.semantics[0] = 2;
	assert (NavPolicy_AddRule (&policy, 1, 1, 5));
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.transitions[0].portal == 1 && Near (path.cost, 48 + 2 + 64 + 3 + 48));
	NavPolicy_Init (&policy);
	NavGraph_Free (&g);

	/* A room with two ways through it. */
	NavGraph_Init (&g, 1);
	nav_masks_t road = {.semantics = {1}}, mud = {.semantics = {2}};
	assert (NavGraph_AddArea (&g, NULL) == 0 && Rect (&g, 0, 0, 64, 128, NULL) == 0 && Rect (&g, 64, 64, 128, 128, &mud) == 1);
	assert (Rect (&g, 64, 0, 128, 64, &road) == 2 && Rect (&g, 128, 0, 192, 128, NULL) == 3 && NavGraph_Finish (&g, NULL));
	start = (nav_location_t){0, {16, 64, 0}}; goal = (nav_location_t){0, {176, 64, 0}};
	const double through = 16 + 2 * sqrt (64 * 64 + 32 * 32) + 16;
	/* Equal either way: the lower index wins. */
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && Near (path.cost, through) && path.polygon_count == 3 && path.polygons[1] == 1);
	/* Mud is four times as slow and costs a quarter to enter: take the road. */
	assert (NavPolicy_AddRule (&policy, 1, 4, 0.25));
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && Near (path.cost, through) && path.polygons[1] == 2);
	/* An agent that must not use roads wades through. */
	policy.predicate[NAV_POLYGON].forbidden_any[0] = 1;
	const double wading = 16 + 4 * sqrt (64 * 64 + 32 * 32) + 0.25 + sqrt (64 * 64 + 32 * 32) + 16;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && Near (path.cost, wading) && path.polygons[1] == 1);
	g.polygons[1].enabled = false;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_NO_LOCAL_ROUTE);
	/* The Area's own cost is paid once for the stretch inside it. */
	NavPolicy_Init (&policy);
	g.polygons[1].enabled = true; g.areas[0].masks.semantics[0] = 4;
	assert (NavPolicy_AddRule (&policy, 2, 2, 10));
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && Near (path.cost, 2 * through + 10));
	policy.predicate[NAV_AREA].forbidden_any[0] = 4;
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_LOCATION_NOT_FOUND);
	NavPolicy_Init (&policy);
	NavGraph_Free (&g);

	/* Steering: east, then north round the inside corner at (64, 64). */
	NavGraph_Init (&g, 1);
	assert (NavGraph_AddArea (&g, NULL) == 0 && Rect (&g, 0, 0, 64, 64, NULL) == 0 && Rect (&g, 64, 0, 128, 64, NULL) == 1);
	assert (Rect (&g, 64, 64, 128, 192, NULL) == 2 && NavGraph_Finish (&g, NULL));
	start = (nav_location_t){0, {32, 32, 0}}; goal = (nav_location_t){0, {120, 180, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.polygon_count == 3 && path.crossing_count == 2);
	assert (At (path.crossings[1].left, 64, 64) && At (path.crossings[1].right, 128, 64));
	assert (path.target_count == 2 && At (path.targets[0], 64, 64) && At (path.targets[1], 120, 180));
	/* A goal the start can see needs no corner. */
	goal = (nav_location_t){0, {120, 100, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.target_count == 1 && At (path.targets[0], 120, 100));
	/* The way back turns on the same corner. */
	goal = (nav_location_t){0, {120, 180, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &goal, &start, &path) == NAV_PATH_FOUND && path.target_count == 2 && At (path.targets[0], 64, 64) && At (path.targets[1], 32, 32));
	NavGraph_Free (&g);

	/* A teleporter: the Portal's two spans lie apart. */
	NavGraph_Init (&g, 1);
	assert (NavGraph_AddArea (&g, NULL) == 0 && Rect (&g, 0, 0, 64, 64, NULL) == 0 && NavGraph_AddArea (&g, NULL) == 1 && Rect (&g, 1000, 1000, 1064, 1064, NULL) == 1);
	const float pad[2][3] = {{64, 0, 0}, {64, 64, 0}}, landing[2][3] = {{1000, 1000, 0}, {1000, 1064, 0}};
	assert (NavGraph_AddPortal (&g, 0, pad, 1, landing, false, 7, NULL) == 0 && NavGraph_Finish (&g, NULL));
	start = (nav_location_t){0, {32, 32, 0}}; goal = (nav_location_t){1, {1032, 1032, 0}};
	assert (NavSearch_FindPath (s, &g, &policy, &start, &goal, &path) == NAV_PATH_FOUND && Near (path.cost, 32 + 7 + 32));
	assert (At (path.transitions[0].entry, 64, 32) && At (path.transitions[0].exit, 1000, 1032));
	NavGraph_Free (&g);

	NavPath_Free (&path);
	NavSearch_Destroy (s);
}

/* Grids with random rates, penalties, closed cells and closed edges: the fast
 * search finds the plain search's cost and corridor, with less work. */
static void TestParity (void)
{
	nav_search_t *s = NavSearch_Create ();
	uint32_t found = 0, missed = 0, field_routes = 0;
	uint64_t fast_work = 0, plain_work = 0;
	for (int world = 0; world < 40; ++world)
	{
		const int side = 3 + (int)Random (8);
		nav_graph_t g;
		NavGraph_Init (&g, 1);
		assert (NavGraph_AddArea (&g, NULL) == 0);
		for (int y = 0; y < side; ++y)
			for (int x = 0; x < side; ++x)
			{
				/* Equal rates on most cells, so that ties are common. */
				nav_masks_t masks = {.semantics = {Random (4) ? 0 : (uint64_t)1 << Random (3)}};
				assert (Rect (&g, 64.0f * x, 64.0f * y, 64.0f * x + 64, 64.0f * y + 64, &masks) == (uint32_t)(y * side + x));
			}
		assert (NavGraph_Finish (&g, NULL) && g.adjacency_count == (uint32_t)(4 * side * (side - 1)));
		for (uint32_t i = 0; i < g.polygon_count; ++i) g.polygons[i].enabled = Random (8) != 0;
		for (uint32_t i = 0; i < g.adjacency_count; ++i) g.adjacencies[i].enabled = Random (10) != 0;
		nav_policy_t policy;
		NavPolicy_Init (&policy);
		assert (NavPolicy_AddRule (&policy, 0, 3, 0) && NavPolicy_AddRule (&policy, 1, 1, 20) && NavPolicy_AddRule (&policy, 2, world % 3 ? 0.5 : 0, 0));
		for (int query = 0; query < 50; ++query)
		{
			const uint32_t from = Random (g.polygon_count), to = Random (g.polygon_count);
			const float start[3] = {g.polygons[from].centroid[0] + (float)Random (40) - 20, g.polygons[from].centroid[1] + (float)Random (40) - 20, 0};
			const float goal[3] = {g.polygons[to].centroid[0] + (float)Random (40) - 20, g.polygons[to].centroid[1] + (float)Random (40) - 20, 0};
			double plain = -1, fast = -1;
			uint32_t plain_corridor[128], plain_count = 0, fast_count = 0;
			const bool plain_found = NavSearch_Local (s, &g, &policy, from, start, to, goal, true, &plain);
			if (plain_found)
			{
				const uint32_t *corridor = NavSearch_Corridor (s, &plain_count);
				assert (plain_count <= 128);
				memcpy (plain_corridor, corridor, plain_count * sizeof (*corridor));
				plain_work += NavSearch_Expanded (s);
			}
			const bool fast_found = NavSearch_Local (s, &g, &policy, from, start, to, goal, false, &fast);
			assert (fast_found == plain_found);
			if (!fast_found) { ++missed; continue; }
			++found;
			fast_work += NavSearch_Expanded (s);
			const uint32_t *corridor = NavSearch_Corridor (s, &fast_count);
			assert (fabs (fast - plain) <= 1e-9 * (1 + plain));
			assert (corridor[0] == from && corridor[fast_count - 1] == to);
			/* A corridor is a chain of enabled edges between usable cells. */
			for (uint32_t i = 1; i < fast_count; ++i)
			{
				bool linked = false;
				const nav_polygon_t *polygon = &g.polygons[corridor[i - 1]];
				for (uint32_t a = polygon->adjacency_first; a < polygon->adjacency_first + polygon->adjacency_count; ++a)
					linked |= g.adjacencies[a].to == corridor[i] && g.adjacencies[a].enabled;
				assert (linked && g.polygons[corridor[i]].enabled);
			}
			assert (fast_count == plain_count && !memcmp (corridor, plain_corridor, fast_count * sizeof (*corridor)));
		}
		/* One search for every start: the field's cost from each polygon is
		 * the plain search's from that polygon's centre, and following it
		 * leads to the goal over enabled edges at that cost. */
		nav_field_t field;
		NavField_Init (&field);
		for (int query = 0; query < 6; ++query)
		{
			const uint32_t to = Random (g.polygon_count);
			const bool usable = g.polygons[to].enabled;
			assert (NavSearch_Field (s, &g, &policy, to, &field) == usable);
			if (!usable) continue;
			assert (field.goal == to && field.count == g.polygon_count && field.cost[to] == 0 && field.next[to] == NAV_NONE);
			for (uint32_t from = 0; from < g.polygon_count; ++from)
			{
				double plain;
				const bool reached = from == to || (g.polygons[from].enabled && NavSearch_Local (s, &g, &policy, from, g.polygons[from].centroid, to, g.polygons[to].centroid, true, &plain));
				assert (reached == (field.cost[from] < INFINITY));
				if (!reached || from == to) { assert (field.next[from] == NAV_NONE); continue; }
				const double expected = plain - NavPolicy_Penalty (&policy, &g.polygons[from].masks);
				assert (fabs (field.cost[from] - expected) <= 1e-9 * (1 + expected));
				uint32_t at = from, steps = 0;
				while (at != to)
				{
					const nav_adjacency_t *edge = &g.adjacencies[field.next[at]];
					assert (edge->from == at && edge->enabled && g.polygons[edge->to].enabled && field.cost[edge->to] < field.cost[at] + 1e-12 && ++steps <= g.polygon_count);
					at = edge->to;
				}
				++field_routes;
			}
		}
		NavField_Free (&field);
		NavGraph_Free (&g);
	}
	assert (field_routes > 2000);
	/* Both outcomes were exercised, and the estimate saved work. */
	assert (found > 500 && missed > 100 && fast_work < plain_work);
	printf ("parity: %u routes, %u without; polygons expanded %llu fast, %llu plain\n", found, missed, (unsigned long long)fast_work,
		(unsigned long long)plain_work);
	NavSearch_Destroy (s);
}

int main (void)
{
	TestGraph ();
	TestPolicy ();
	TestPaths ();
	TestParity ();
	puts ("PASS: navigation graph, policy, paths and search parity");
	return 0;
}
