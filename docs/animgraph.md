# Animation graph and choreography: design

Status: design for the phases after Phase 1. Phase 1 (in the tree now) is the clip format, its reader and sampler,
the pose utilities and clips playing on entities: see [mdxanim.md](mdxanim.md). Everything below the "Phase 1" line
in [Phases](#phases) is a plan, not code.

The direction: a **hybrid of an animation graph and a choreography timeline**. The graph decides how a character
moves from moment to moment (locomotion, turning, looking, gesturing, reacting) from parameters that gameplay sets;
the timeline, grown out of the [Faceposer](faceposer.md), drives those parameters and plays clips, lines and faces
at authored times for scripted scenes. One runtime does both: a timeline track is just another writer of graph
parameters and another source of layers.

The character this is designed around is **Henry**, the main NPC of Episode One. He walks ahead of the player with
his back to them, talking. He looks back over his shoulder, spins round, side-steps and shimmies, talks with his
hands, and, a medicated paranoid schizophrenic, keeps scanning: corners, doorways, shadows, behind himself. Every
feature below is in the MVP because Henry needs it; Gus and Brian use the same systems with calmer settings.

## Sources: what is public and what is ours

Valve's AnimGraph 2 (Source 2: Deadlock, Counter-Strike 2) is not documented by Valve. What is public:

| Fact | Source |
| --- | --- |
| AnimGraph 2 is taken from Bobby Anguelov's **Esoterica** engine (MIT); Source 2 adds nodes such as `ChainLookatNode`, `FollowBoneNode`, `BodyGroupNode`, `IsInactiveBranchConditionNode`. | s2v.app, Source 2 Viewer's format support page ("Animgraph 2 system is taken from the Esoterica animation system"). |
| The asset types: `.vnmgraph` (compiled by CompileNmGraph), `.vnmskel` (skeleton and bone masks), `.vnmclip` (CompileNmClip; carries events), `.vnmvar` (deprecated). AnimGraph 1 (Half-Life: Alyx) is `.vanmgrph`. | source2.wiki, the asset types list. |
| ValveResourceFormat plays AG2 graphs through a C# port of Esoterica's runtime, without its pose tasks. | ValveResourceFormat pull request #1098 (merged October 2026). |
| Deadlock's heroes use AG2; CS2's Workshop Tools ModelDoc compiles `NmSkeletonReference` and AnimGraph2. | Divine Skins wiki. |
| Esoterica's design: graph definition vs instance, value and pose nodes, a task system for poses, sync tracks, transitions, bone masks, root motion. | Esoterica's source on GitHub (MIT, © Bobby Anguelov, with Kirill Bazhenov), its README and the talk linked there (YouTube `R-T3Mk5oDHI`). |

Everything else here is **inferred** or **ours**. "Valve does X" is never claimed beyond the table; "Esoterica does
X" means its public source does. Where this design follows Esoterica it says so; no Esoterica code is copied into
Quiver. If a later phase adapts any of it, that file keeps Esoterica's MIT notice beside Quiver's licence.

## The shape of it

- A graph is authored as text (an editor can come later), compiled to a **definition**: flat arrays of node
  settings, shared by every character using that graph. A character holds a small **instance**: per-node state
  (times, weights, the active state of each state machine) and its parameter values. Thousands of NPCs could share
  one definition; Quiver has few, but the split also makes hot-reload and saving simple. (Esoterica: GraphDefinition
  and GraphInstance.)
- Nodes are of two kinds. **Value nodes** compute a number, a bool, an ID, a vector, a target or a bone mask each
  frame (parameters, maths, comparisons, conditions). **Pose nodes** produce a pose, or rather register **tasks**
  that will produce it. (Esoterica's split; its value types are Bool, ID, Float, Vector, Target and BoneMask, and
  this keeps the same set.)
- Pose nodes do not blend bones themselves. Updating the graph walks the active nodes, advances their times and
  weights, and emits a list of **tasks** (sample clip, blend, add, mask, look-at, IK...). The task list is then run
  over pose buffers. This separates deciding from computing: the decision pass is cheap and serial; the task pass is
  the work, and can be cached, reordered or threaded later. (Esoterica's TaskSystem: Sample, Blend, CachedPose,
  DefaultPose, FootIK, Ragdoll, Scale, TwoBoneIK, BoneMask tasks and a pool of masks.)
- The end of the task list is a local pose; `AnimPose_ToModel` makes model-space matrices, which go into the same
  per-entity joint override that ragdolls and Phase 1 clips use (`CL_AnimPose`), so every renderer path (raster,
  BLAS skinning, radiance) draws it unchanged.

## MVP node set

### Value nodes

| Node | Output | Notes |
| --- | --- | --- |
| `Param` (bool, float, ID, vector, target) | its type | A named parameter, set from Quiverscript, the timeline or C. The only way in. |
| `Const` | any | |
| `Math` (add, mul, clamp, remap, lerp), `Compare`, `And`/`Or`/`Not` | float, bool | |
| `Damp` | float, vector | A critically damped spring toward its input, with a half-life: smooths a speed or a direction from gameplay. |
| `AngleBetween` | float | Signed yaw from facing to a direction (movement, a target): the input of turn-in-place and of the blendspace's facing offset. |
| `StateTime`, `StateEvent`, `ClipEvent` | float, bool | How long in a state, whether an event (id, foot, tag) fired this frame in the active clips. Transition conditions. |
| `IsInactiveBranch` | bool | True while its branch is fading out (named after the Source 2 node; useful to stop re-triggering). |
| `BoneMask`, `BoneMaskBlend`, `BoneMaskSelect` | mask | A mask from the skeleton's named masks or a spec (`"spine=0.3 chest+"`, Phase 1's syntax), blends of two, a choice by ID. |
| `TargetFromEntity`, `TargetFromPoint`, `TargetFromBone` | target | A world point or entity (with an offset bone, e.g. the player's head) to look at or reach. |
| `Attention` | target, float | The output of the [attention layer](#the-attention-and-gaze-layer): who or what to look at now, how strongly. |

### Pose nodes

| Node | Henry needs it for | Notes |
| --- | --- | --- |
| `Clip` | everything | Samples one `.mdxanim`: loops, rate, start offset, root motion out, events out. Pose or additive. |
| `Blend1D` | walk to run by speed | Clips on a line by a parameter, synchronised by sync events. |
| `Blendspace2D` | walking ahead while facing elsewhere; strafing; backing up; side-stepping and shimmying | Clips at points of a 2D space (velocity in the character's facing frame: forward and sideways), triangulated at compile time; the sample is the triangle's barycentric blend, synchronised by sync events. The facing (where the body and head point) and the movement direction differ: the graph's facing parameter turns the character, the movement direction picks the point in the space. Backward and strafe clips are corners of the space. |
| `StateMachine` | idle, walk, turn, spin, react | States are subgraphs; transitions below. |
| `Transition` (in a state machine) | turning round, starting and stopping | Duration, blend curve, sync options, bone-mask blend-in, root motion mode (below). |
| `TurnInPlace` (a state with clips) | turning to face the player, to face a corridor | Picks a turn clip by the angle (`AngleBetween`: 45°, 90°, 180° left and right), matches the remaining angle with root motion warping, ends in idle. |
| `Spin` transition | spinning round to face the player mid-walk | A one-shot 180° pivot clip (left foot or right foot by the sync phase of the walk), then into the new facing's locomotion with the movement direction unchanged: walking backwards or strafing on. |
| `Layer` | gestures over walking, breathing, flinches | Over a base: a pose layer under a bone mask (`Overlay`), an additive layer (`Additive`), or a layer blended in model space so the upper body keeps its world orientation while the hips turn (`ModelSpace`). Weight and mask are value inputs, so the timeline and the attention layer can fade them. (Esoterica's LayerBlendNode has the same three modes.) |
| `TimeScale` | the distraction beat's held gesture | Plays its child faster, slower or stopped (rate eases from a parameter). A frozen layer holds its pose. |
| `LookAtChain` | looking over his shoulder; at the player; at corners | Spread over spine, neck, head and eyes with limits; [below](#the-look-at-chain). Source 2 has a `ChainLookatNode` of this kind (its internals are not public). |
| `FollowBone` | a hand on a rail, a prop in the hand | Puts a joint on another's transform (Source 2 also has one). |
| `TwoBoneIK`, `FootLock` | feet that stay on stairs, a hand to a door handle | Phase 4. |
| `Ragdoll` blend | falling, being hit | Phase 4, over the existing ragdoll. |
| `Face` | lip sync and expressions | Not a pose node: the face is morph weights, layered after the graph (see [Face and lip sync](#face-and-lip-sync-at-any-head-angle)). |
| `MotionMatch` | (optional) the locomotion state's inner clip choice | Phase 5; [below](#motion-matching-later). |

### Additive clips and per-bone masks (in Phase 1 already)

Gestures over locomotion are the core of Henry, so the pieces they need are in the tree now and will not change:

- A clip can be **additive** (`CLIP` flag 2): each track is a change from a reference pose (the turn after the
  joint's own, a move, a size ratio). The add-on writes them from the rest pose, the first frame or a chosen frame.
  A joint with no track is no change.
- `AnimPose_Add` adds an additive pose over any pose by a weight and an optional per-joint mask;
  `AnimPose_MakeAdditive` makes one from two poses (a runtime additive of a pose clip, for one authored as a pose).
- `AnimPose_Blend` blends two poses by a weight and an optional per-joint mask; `AnimMask_Build` makes masks from
  text (`"* jaw+=0"`, `"spine=0.3 spine1=0.6 chest+"`).
- `anim_layer` plays a layer under a mask today, blended for a pose clip and added for an additive one. The graph's
  `Layer` node is that, with more than one layer.

## Definition and instance

**Definition** (compiled, read-only, shared; one allocation):

- a header: version, skeleton hash (the `.mdx` joint names and parents, so a graph is refused on the wrong
  skeleton), counts;
- the node table: for each node its type (u16), the offset of its settings in a settings blob, and the indices of
  its inputs (into the same table). Nodes are sorted so inputs come before users; the root pose node is last;
- the settings blob: per node type, a plain struct (a clip index and loop flag; a blendspace's points and
  triangles; a transition's duration and options);
- tables: the clips used (paths, loaded through the Phase 1 cache), the bone masks (weights per joint, precomputed),
  the parameters (name, type, default, index into the instance's value array), state machine and transition
  tables, string IDs (32-bit hashes of names with the names kept for tools and errors).

**Instance** (per character; small, plain data, so it can be saved):

- the parameter values (one array of floats and vectors, bools as floats);
- per node a small state slot of a size the definition knows (a clip's time and last time; a blend's weight; a
  state machine's active state, transition and its elapsed time; a damp's velocity);
- which nodes were updated this frame (a bit array) and the frame number, for value node caching;
- the pose buffers are not in the instance: a pool shared by all characters, borrowed during the task pass.

Updating is: (1) parameters written; (2) the pose node tree from the root is updated with the frame's delta time:
each active node advances its state, asks its value inputs (computed once a frame, cached), and registers tasks;
inactive branches are not touched (a state machine updates only its active state and, during a transition, the
outgoing one); (3) tasks run; (4) the result goes to the renderer and the root motion to gameplay; (5) events
collected during (2) go to Quiverscript and sound.

## The task system

A task has a type, up to two input tasks (by index in this frame's list), its parameters and an output pose
buffer. Types for the MVP: `Sample` (clip, time), `DefaultPose` (bind), `Blend` (weight, mask), `Add` (weight,
mask), `TimeHold` (a cached pose from an earlier frame: what a frozen layer keeps), `ModelSpaceBlend`, `LookAt`
(chain settings, target), `Mask` (apply a mask to a pose before a layer). Phase 4 adds `TwoBoneIK`, `FootLock`,
`Ragdoll`. Phase 5 adds `MotionMatchSample`, which is just `Sample` with a clip and time chosen by a search: the
search happens in the update pass (a value-side decision), so the task system needs no new idea for it.

Tasks know about poses only: no entities, no parameters, no graph. They run in order on the main thread before
drawing, as Phase 1's clips do; the list could later run on a worker per character.

## State machines, transitions and sync

A state is a pose subgraph plus optional entry and exit events. A transition has a condition (a bool value node),
a priority, and options (Esoterica's transition node has these, and the set is sound):

- duration and blend curve; **clamp** the duration to what is left of the source;
- **synchronised**: the target's time follows the source's sync track during the blend;
- **start time**: from zero, matched to the source's time, to the same sync event index, to the same sync event ID
  (left foot to left foot), or to the same percentage through the event;
- a **bone mask** the blend sweeps in with (the upper body first: turning to look before the legs follow);
- **root motion**: blend the two, add the target's to the source's, or ignore the source.

**Sync tracks**: a clip's `sync` events divide it into intervals; a position is (event index, fraction through
it). Blends and transitions that are synchronised play every input at the same sync position, so a walk and a run
put their feet down together whatever their lengths. Phase 1's reader already gives this (`MDXAnim_SyncTime`).
Clips with no sync events have one interval, the whole clip.

## Bone masks

Masks are named in the skeleton's companion data (`upper_body`, `head_neck`, `left_arm`, `face_bones`) or written
inline in the graph text with Phase 1's syntax. Each is precompiled to a weight per joint. A mask's weights are
classified when made, all zero, all one or mixed (as Esoterica's masks are), so a layer whose mask is all zero is
skipped and one that is all one is a plain blend.

Henry's main masks: `upper_body` = `spine=0.25 spine1=0.6 chest+` (a gesture fades in up the spine; joints not
named, the hips and legs, stay 0, so the legs keep walking), `arms` = `clavicle_l+ clavicle_r+`, `head_neck` = `neck+`, and for the look-at the
chain's own distribution (below), not a mask.

## Root motion

A clip's `ROOT` chunk is the character's motion over the clip (Phase 1 writes and reads it). The graph blends root
motion like poses, and returns a delta (move and yaw) each frame. Gameplay decides: for Henry walking ahead, the
**server** moves the entity along his path (navigation, docs/navigation.md) and the graph picks clips to match the
velocity (root motion only checked against it, foot sliding minimised by sync and the blendspace); for scripted
moves (a spin, a side-step into a doorway, a turn in place) the **root motion** moves him, the server taking the
delta. Turn-in-place warps the turn clip's yaw to the exact angle needed. Which is used is a per-state option.

**Decided (Eugene): a mix.** Root motion drives scripted sequences; navigation and gameplay move the character the
rest of the time, the graph matching the clips' speed to the velocity. Each state says which: `root ignore`,
`extract` or `drive` (built in Phase 2: below).

## Events

Clip events pass through the graph with the weight of the branch they came from; a footstep from a clip blending
out at 10% is dropped below a threshold. Kinds: `foot` (sounds, dust, foot locking later), `sound`, `id` (game
events: `grab`, `release`), `sync` (sync tracks only), `tag` ranges (motion matching, "interruptible here",
"safe to turn here"). Graph events are added by states (entered, left, fully in) and by the timeline. They reach
Quiverscript as a callback per entity (`anim_event(entity e, string id, float kind)` in a system), and sound
directly.

## The parameter interface to Quiverscript

Parameters are the graph's only input. Quiverscript sets them by name on an entity; the timeline sets them by track;
C (the attention layer, navigation) sets them through the same function. Names are hashed at load time; builtins
take strings for ease and cache the hash.

| Builtin (as planned; see Phase 2 below for what was built) | What it does |
| --- | --- |
| `float anim_graph(entity e, string graph)` | Gives e a graph (a compiled `.mdxgraphc`), or none. 1 if it loaded. |
| `void anim_set(entity e, string param, float v)` | A float or bool parameter. |
| `void anim_setv(entity e, string param, vector v)` | A vector parameter (a velocity, a direction, a point). |
| `void anim_target(entity e, string param, entity t, string bone, vector offset)` | A target parameter: an entity, at a joint of its model or its origin, plus an offset. `world` and an offset for a point. |
| `void anim_trigger(entity e, string id)` | A one-frame ID parameter, for transitions on events ("spin", "flinch"). |
| `float anim_get(entity e, string param)` | Reads one back (also graph outputs: `state`, `turn_remaining`). |

Phase 1's `anim_play`, `anim_stop`, `anim_layer` stay as the simplest way in: they become a built-in graph of one
clip state and one layer.

The **locomotion parameters** are fixed by convention so that every graph, and later motion matching, reads the
same ones: `move_velocity` (vector, the character's frame), `move_speed`, `facing` (desired yaw), `turn_angle`
(desired minus current), `look_target` (target), `look_weight`, `gesture_weight`, `trajectory` (below; a vector
array parameter: future positions and facings at fixed times). Gameplay (the server's movement code, navigation)
writes them every frame.

## The look-at chain

Henry looks back over his shoulder while walking away, at the player, and into corners. One node does it, after
locomotion and gesture layers and before the face:

- **The chain**: joints from the spine up, each with a share of the turn and limits: for a human skeleton, `spine`
  10%, `spine1` 15%, `chest` 20%, `neck` 25%, `head` 30% of the head's yaw and pitch, and the eyes the rest. Shares
  and limits are per character (a stiff Brian turns his whole body sooner).
- **Limits** per joint (yaw, pitch, a cone), and for the whole chain: past about 110° of yaw (behind him) the
  look-at gives up the target or, if the graph allows, raises a `turn_needed` output so the state machine plays a
  turn or spin. The eyes have their own limits (about ±35° yaw, ±25° pitch) and reach first.
- **Solving**: for the target point in model space, the head's desired aim is found from its current pose (after
  locomotion and gestures, so a gesture's nod is kept); the needed rotation is split by the shares, clamped per
  joint, and each joint's share applied as an additive turn about axes in the character's frame, from the bottom up,
  re-aiming at each joint so the head ends on target (two iterations are plenty). Eyes are aimed last, from where the
  head ended, so they make up what the limits cut.
- **Acquire and release**: the chain's weight and its aim are springs: the eyes snap (a saccade: 30-60 ms), the head
  follows with a half-life of about 0.15-0.25 s, the spine slower (0.3-0.4 s). Releasing eases back to the pose under
  it. A new target re-aims the springs from where they are, never from rest, so nothing pops.
- **Inputs**: target, weight, and the attention layer's style (saccade or pursuit, intensity) as value inputs.
  Outputs: the angle still to go and whether it hit a limit.

## The attention and gaze layer

A shared system (C, client-side, per character) that decides **what a character looks at**, and feeds the look-at
chain's target, weight and style. Henry is paranoid and medicated: he keeps checking his surroundings, and the
point is that it shows effort without every movement being a tell. Gus and Brian use it with calm settings
(someone who looks at whoever talks and now and then elsewhere).

**Candidates** come from three places and are gathered a few times a second:

1. **Placed points of interest**: an entity in the map (`info_attention` with `weight`, `cooldown`, `radius`,
   `tags`) or a Quiverscript call (`attention_point(vector p, float weight, float cooldown, string tag)`,
   `attention_entity(entity e, ...)`). A buzzing light, a door that was slammed, a stain.
2. **Found automatically**, near him (a radius, in front and behind), by cheap map queries: **corners** and
   **doorways** (a fan of traces at head height: a long trace beside a short one is an opening; an abrupt change in
   distance between neighbouring traces is a corner), **dark areas** (the lightmap or the radiance probe at a point
   below a threshold), and **behind** (a point a few metres back along his path). Found candidates are cached per
   area and refreshed as he moves.
3. **People**: the player (their head), and whoever is talking (from the conversation system and lip sync: a voice
   playing on an entity makes it a strong candidate while it plays).

**The scheduler** picks a target by weighted random choice among candidates in range and line of sight, with:

| Parameter (per character) | Henry | Gus | What it does |
| --- | --- | --- | --- |
| `anxiety` | 0.7 | 0.1 | Glance rate (glances a minute rise with it), how far he turns for one (a high anxiety accepts targets further behind), and how much found candidates (corners, dark) weigh against people. |
| `hold` | 0.4-1.2 s | 1.5-4 s | How long a glance holds before the next choice (random in the range). |
| `return_bias` | 0.6 | 0.8 | How often the next pick is back to the main target (the player, the speaker). |
| `eye_style`, `head_style` | saccade, quick pursuit | saccade, slow pursuit | Eyes jump; the head turns with springs, quick or slow. |
| `cooldown` | per candidate | | A looked-at candidate's weight drops to zero, then recovers over its cooldown, so he does not check the same corner twice in a row. |
| `double_take` | 0.15 | 0.02 | Chance that a glance away is followed by a quick second look (eyes and head back to it for 0.2-0.3 s after returning). |

Glances prefer **natural moments**: candidate weights are multiplied up while he is walking and not talking, at a
pause in his line, and at conversation segment boundaries, and down mid-sentence. Most of his scanning therefore
happens while he walks or between phrases, and few glances interrupt speech.

**Interrupts and suppression**: the timeline and Quiverscript can (a) **override**: force a target for a time
(`attention_force(entity who, entity target, float time)`; the scheduler is suspended); (b) **suppress**: scale
intensity and rate down, or to zero, for a scripted beat (`attention_level(entity who, float level)`, a timeline
`attention` track's curve); (c) **interrupt**: a stimulus (a sound, a door) is pushed with a high weight and is
picked at once, with a double-take chance. When a beat ends, the scheduler resumes from its own state, not from a
restart.

The layer only chooses targets and styles. Turning is the look-at chain's job, with its distribution and limits, so
a glance and an authored look behave the same, and lip sync, which is morphs, is untouched by it.

### The distraction beat

A glance while he talks that shows the effort: he loses the thread for a moment. It is a coordinated sequence
across layers:

1. **Eyes first**: the eyes saccade to the target; the head and then the spine follow after a delay (about 80-120
   ms, then the springs above).
2. **Hands hold**: the upper-body gesture layer's `TimeScale` eases to about 0 over a quarter of a second and holds
   for half a beat (a beat being a parameter: about 0.5 s), then eases back to 1. The gesture freezes mid-motion
   rather than dropping, which reads as a mind elsewhere.
3. **Face settles**: while the voice is silent, the face holds what it had (the lip sync's face at the pause) or
   settles toward a neutral, slightly tense expression (a face layer: brows down, lips pressed).
4. **The sentence resumes**: the eyes come back first, then the head, the gesture's time scale eases back, and the
   next words play.

The voice cannot be paused at runtime: a `.wav` plays through. The silence must therefore be **in the recording**
or **between two lines**. Two ways:

- **(a) Authored**: a timeline event `distract` (target, duration, intensity) placed on a pause that is already in
  the VO (the actor's own hesitation), or between two segments of a conversation (below). The timeline drives the
  attention layer's override and the gesture's time scale for its duration.
- **(b) Automatic** (optional, per character): from the `.lipsync`'s `WORD` chunk (word start and end times),
  pauses of at least about 300 ms are found when a line starts; in such a pause, a distraction is triggered with a
  probability set by `anxiety`, aimed at the attention layer's best candidate, its length fitted inside the pause.

Eugene's rule: the beat must show the effort without making every movement a tell. So beats are **sparse**: a
cooldown per character (say 20-40 s for Henry, never for Gus), at most one per line, never on the first line of a
scene, and the automatic mode off in scripted beats unless the timeline turns it on. Most of his glances are
ordinary ones in pauses and while walking; the beat is the exception.

## Face and lip sync at any head angle

The face is morph targets on the `.mdx`. Morphs are applied to the vertices before skinning (docs/mdx.md), so a
mouth shape moves with the head whatever the neck and spine do: lip sync keeps working at any head angle, and
over any clip, layer or look-at. The order each frame is: graph pose (body, look-at), then morph weights: clip
curves, face layers (expressions, the distraction beat's settle), then lip sync over them with its cover (Phase 1's
`clip * (1 - cover) + lip`). The look-at adds nothing to the face except the eyes, which are joints.

The Faceposer's camera turns about the face's middle at rest from the entity's yaw (faceposer.md); with a graph
playing, it should follow the head joint instead (Phase 3, with the timeline).

## The choreography timeline

The Faceposer is a timeline already: a ruler, a waveform, tracks (words, phonemes, face curves), a playhead, the
character drawn by the game's own code. The choreography timeline is that editor grown from one line on one face
to a **scene**: several actors, several lines, and tracks that drive the graph. As with Source's Faceposer and its
`.vcd` scenes (public knowledge from the Source SDK), the timeline is authored data played by the engine; this
design does not try to match Valve's format.

A **scene** has actors (bound to entities by name when it plays) and per actor tracks:

| Track | Drives | Items |
| --- | --- | --- |
| `conversation` | the conversation system (below) | segments: lines that can be interrupted |
| `line` | a voice line with its lip sync and captions | a `.wav` with its `.lipsync`, at a time |
| `face` | face layers over lip sync | expression clips or curves, with fades |
| `gesture` | the upper-body `Layer` | clips (pose under `upper_body`, or additive), weight curves, time scale |
| `look` | the look-at chain | target (an actor, an entity, a point, the player), weight curve, style |
| `attention` | the attention layer | level curve (suppress, raise), forced targets, `distract` events |
| `move` | locomotion parameters | path points or an entity to follow, speed, facing (so he can walk one way and face another) |
| `param` | any graph parameter | curves and triggers (`spin`, `turn`) |
| `event` | Quiverscript | named events at times |

A timeline track writes graph parameters and triggers; it never poses bones itself. So a scripted look and a
gameplay look go through the same look-at, and when a track ends, gameplay takes over from where the track left
things (each track's last values ease out over its fade). The Faceposer's existing editing (words, phonemes,
curves, re-bake) stays as the editor of a single `line` item.

### Interruptible conversations

GTA V's ambient dialogue is the reference for how this should feel: talk that survives the player doing things.

- A **conversation** is a sequence of short recorded **segments**, each its own `.wav` and `.lipsync` with its
  caption (docs/captions.md), and an ID. Segment boundaries are where a conversation can stop and resume cleanly,
  and are safe spots for the distraction beat (a beat between two segments needs no pause in the recording).
- An **interruption** (a scripted event, the player doing something, Henry's own distraction, the player leaving)
  has a rule: **wait** for the current segment to end, or **cut** it with a short fade (about 0.1 s) and a cut-off
  reaction line ("—wait."). Rules are per conversation and per interrupt kind, with priorities: a gunshot cuts, a
  glance waits.
- Then **reaction lines** play (from the interrupt, if it has any). When the interruption clears, a **bridge line**
  plays ("...anyway, where was I"), drawn from a per-character pool without repeats until the pool is used, and the
  conversation **resumes**: a segment that was cut replays from its start; one that had finished goes on to the next.
- **The player leaving** is an interruption too: a listener radius plus line of sight, with hysteresis (leave at,
  say, 9 m or 2 s out of sight; come back inside 6 m and in sight), so walking at the edge does not stutter. On
  leaving: pause at the segment boundary or cut, by the rule; optionally a "where are you going?" line; the NPC
  waits and idles, follows, or beckons, as the scene says. The conversation's state (which segment, which bridge
  lines were used) is kept. On return: a **rejoin bridge** line ("as I was saying") and the conversation goes on
  where it was, not from the start. Options: after a long absence, a **summary line** ("so, the short of it: the
  lab's sealed") before resuming; after a timeout, the conversation is **abandoned** or **reduced** to a short
  version (a named alternative segment list).
- Quiverscript and the timeline drive it by IDs: `convo_start(entity who, string id)`, `convo_interrupt(entity who,
  string kind, float priority)`, `convo_clear(entity who)`, `convo_state(entity who)` (segment index, waiting,
  interrupted, done), and events back (`segment_started`, `segment_done`, `interrupted`, `resumed`). Captions follow
  automatically: each segment, reaction and bridge line is a line with its own caption.

In the timeline, a conversation is a `conversation` track whose items are segments: clips that can be interrupted.
Tracks of the same actor tied to a segment (its gestures, looks, a `distract` event between segments) move with it
when it is delayed, replayed or skipped, so the body stays with the words.

## Sequence state machines

The animation graph answers *how a body moves now*. A scripted sequence answers *what happens next in the scene*:
Henry waits by the door until the player is close, talks, breaks off when a shot is fired, goes back to the line he
was on, and at the end walks off and lets navigation have him again. That second machine is **gameplay**, not
animation, and is kept apart from the graph: a **sequence state machine** (SSM) per sequence, hierarchical, run on
the server with the rest of game logic.

**States are beats.** A beat is one of:

- a **timeline** beat: a choreography scene (above) or part of one, played to its end or until left;
- a **conversation segment** beat: one segment of a conversation (its line, captions, the tracks tied to it);
- an **idle/wait** beat: no timeline; the actor idles under an **attention profile** (who he looks at, how
  restless he is, whether he beckons), until a transition fires;
- a **machine** beat: a nested SSM (a conversation is one), so a sequence is a tree of beats.

**Transitions** fire on conditions and events, with the same semantics as the graph's (a condition, an optional
minimum time in the state `after`, priority by order, `*` for "from any state"):

| Source | Examples |
| --- | --- |
| the player | in range (with hysteresis: enter at 6 m, leave at 9 m), in sight, looking at the actor, out of sight for 2 s |
| the beat | line finished, segment finished, timeline ended, a timeline `event` item fired |
| interrupts | interrupted (by kind and priority: a shot cuts, a glance waits), interrupt cleared |
| the world | a trigger touched, a door opened, a timer, a Quiverscript flag or variable, another sequence's state |

**Behaviours** built on those:

- an **interrupt and resume stack**: an interrupt pushes the beat that was playing (with where it was: its segment
  and whether it was cut or ended) and enters a reaction beat; when the interrupt clears, the stack pops through a
  bridge beat back to the saved beat (replayed from its start if it was cut, the next one if it ended). The
  conversation system of the section above is one instance of this stack, not a separate system;
- **branching**: transitions on flags and on what the player did choose the next beat (a shorter version of the
  conversation after a long absence; a different line if the player already opened the lab);
- a **hand-off**: an exit beat gives the actor back to gameplay (navigation, the attention layer's ambient mode)
  with a target (follow the player, walk to a node), and the sequence ends or waits to be entered again.

**Reuse.** The SSM is the graph's state machine at another level: the same state, transition and condition model
(conditions are the same value expressions over the sequence's variables, compiled the same way; `after`, `*`,
priorities), the same text-to-chunked-binary approach (a `.seq` source compiled at load by the shared C compiler into
a definition with `STRS PARM MACH STAT TRAN` chunks plus beat tables), and the same editor concepts, so the
faceposer's graph view can show and edit both. The SSM **never poses bones**: it drives the animation graph only
through **parameters and events**, exactly as the timeline does (`talking`, `look`, `gesture`, `aside`, triggers),
so animation and sequence logic stay separate and either can change without the other.

**Saving.** Only the **current state ID at each level of the tree and the sequence's variables** (and the
interrupt stack, as a list of state IDs) are saved; the machine is rebuilt from its definition on load and entered at
the saved states without replaying their entry events, as the graph is rebuilt from its parameters (below).

### Example: an interruptible conversation with the player leaving and rejoining

The GTA-style pause/resume and the leave/rejoin flow of *Interruptible conversations* above, as one SSM:

    sequence henry_lab_talk
      var segment 0           # the segment the conversation is on
      var cut false           # whether the last segment was cut off
      var absent 0            # how long the player has been away

      state wait_for_player   idle profile watch_door
      state talk              machine conversation
        state seg             segment lab_talk[segment]          # one recorded segment, with its tracks
        state next            # chooses: more segments, or done
        transition seg -> next when line_finished
        transition next -> seg when segment < count(lab_talk) do segment += 1
        start seg
      state react             timeline reaction[interrupt]        # "-wait." / a flinch / a look at the noise
      state bridge            line pool henry_bridges             # "...anyway, where was I"
      state player_left       idle profile look_after_player      # optional "where are you going?" first
      state rejoin            line pool henry_rejoin              # "as I was saying"
      state summary           line lab_talk_summary               # after a long absence
      state hand_off          exit follow player

      transition wait_for_player -> talk when player_in_range(6) and player_in_sight
      transition talk -> react   when interrupted(priority >= cut) do cut = true, push
      transition talk -> react   when interrupted and line_finished do cut = false, push
      transition react -> bridge when interrupt_cleared and line_finished
      transition bridge -> pop   when line_finished                 # back to seg; replayed if cut, next if not
      transition talk -> player_left when not player_in_range(9) or out_of_sight(2) do push
      transition player_left -> rejoin  when player_in_range(6) and player_in_sight and absent < 60
      transition player_left -> summary when player_in_range(6) and player_in_sight and absent >= 60
      transition player_left -> hand_off after 180                  # abandoned: he gives up and follows
      transition rejoin -> pop   when line_finished
      transition summary -> pop  when line_finished
      transition talk -> hand_off when done
      start wait_for_player

Walking through it: the player comes within 6 m in sight, `talk` starts segment 0. A gunshot (priority *cut*) cuts
the segment with a 0.1 s fade, pushes `talk` (segment 2, cut) and plays the reaction; when it clears, a bridge line
from Henry's pool plays and the stack pops back into `talk`, which replays segment 2 from its start. A glance
(*wait*) waits for the segment to end, so the pop goes on to segment 3. If the player walks off past 9 m (or is out
of sight for 2 s), the segment is paused at its boundary or cut by the same rule, `talk` is pushed and Henry idles
watching the player go; coming back inside 6 m plays a rejoin line ("as I was saying") or, after a minute away,
the summary line, and pops back to where he was, never to the start. After three minutes the conversation is
abandoned and Henry is handed back to gameplay, following the player. Throughout, the SSM only sets graph
parameters (`talking` while a line plays, `look` and `look_target` from the attention profile, `gesture`) and
sends events, and a save in the middle stores `talk/seg`, `segment = 2`, `cut = true` and the stack
`[talk]`; loading rebuilds the machine there and the graph snaps to the matching pose.

The syntax above is a sketch; the SSM is design only in Phase 2 (planned for Phase 4 with conversations).

## File formats

All binary formats follow `.mdx`, `.lipsync` and `.mdxanim`: a 16-byte header (magic, version, chunk count, flags),
chunks of four letters, a length, padding to four bytes, unknown chunks skipped, strings in a `STRS` table. Text
sources are compiled by C code in the engine, shared with a command-line tool (`animgraphc`) and the tests: the
engine compiles a `.mdxgraph` as it reads it, so editing a graph needs no separate step (Phase 2 decided this;
see *Phase 2: the graph runtime as built*).

| File | What | Magic | Chunks (planned) |
| --- | --- | --- | --- |
| `.mdxanim` | a clip (Phase 1, done) | `QMDA` | `STRS INFO CLIP TRCK KEYS CURV EVNT ROOT` |
| `.mdxgraph` | a graph's text source | (text) | nodes, parameters, state machines, masks, by name |
| `.mdxgraphc` | a compiled graph definition (Phase 2, done) | `QMDG` | `STRS GRPH PARM VALU POSE KIDS TRIS CLPS MASK MACH STAT TRAN` |
| `.mdxskel` (optional) | named bone masks, look-at chains, foot joints for a skeleton | `QMDS` | `STRS JNTS MASK CHAN FEET` |
| `.choreo` | a scene's text source (the timeline) | (text) | actors, tracks, items |
| `.mdxmm` (Phase 5) | a motion matching database | `QMDM` | `STRS CLPS FEAT NORM` |

These names are provisional: before each is fixed, check it for clashes as `.mdxanim` was (`.mda` and `MDXA` were
rejected).

A graph source as first sketched, for flavour (the language as built, close to this, is in the Phase 2 section):

    graph henry
    skeleton progs/henry.mdx
    param move_velocity vector
    param facing float
    param look_target target
    param gesture_weight float 0
    mask upper_body "spine=0.25 spine1=0.6 chest+"

    machine locomotion
      state idle  clip anim/henry_idle.mdxanim loop
      state walk  blendspace2d move_velocity { 0 0 idle; 60 0 walk_fwd; -40 0 walk_back; 0 40 strafe_l; 0 -40 strafe_r }
      state turn  turn_in_place turn_angle { 90 turn_l90; -90 turn_r90; 180 turn_180 }
      idle -> walk  when move_speed > 5  over 0.25 sync
      walk -> idle  when move_speed < 3  over 0.3  sync match_event_id
      walk -> turn  when abs(turn_angle) > 100 and trigger spin  over 0.15 bonemask upper_body
    layer gestures over locomotion  mask upper_body  weight gesture_weight  mode overlay timescale gesture_rate
    lookat chain human  target look_target  weight look_weight

## Motion matching, later

An optional pose node, used **inside a locomotion state only**, that picks the clip and time to play by searching a
database of clip frames for the best match to (a) the current pose (a few joints' positions and velocities: feet,
hips, hands), (b) the current velocity, and (c) the **future trajectory** (positions and facings at, say, 0.33,
0.66 and 1.0 s ahead), every few frames, and blends to the match. For Henry it would replace the blendspace's
hand-made clip choice in walking (side-steps, shimmies and turns come out of the data instead of a state per move);
everything outside locomotion (gestures, looks, the face, turns triggered by the timeline) stays as above.

The pieces in place so it needs no breaking changes:

- **The clip format**: continuous long takes are fine (`u32` frames, up to a million; keys frame by frame, so
  sampling any frame is direct); `tag` events with durations mark ranges in a take (`tag:walk_fwd` to
  `tag:walk_fwd.end`, `tag:exclude` for bad bits) so the database builder knows what to index and what to skip;
  root motion is in the `ROOT` chunk (the trajectory features come from it); `foot` events give contact for feature
  weights and foot locking.
- **The task system**: the search is a decision in the update pass; it ends in `Sample` tasks and a `Blend`
  (inertialization or a short crossfade). No new task kinds are needed beyond an optional `Inertialize`.
- **The parameter interface**: the trajectory is a parameter (`trajectory`, a fixed array of future points and
  facings in the character's frame), written by gameplay from its path and desired velocity, the same way
  `move_velocity` and `facing` are. A blendspace ignores it; motion matching reads it. Gameplay code does not
  change when the node is swapped.
- **Compiled data**: the database (`.mdxmm`) is built offline from the tagged clips: a feature vector per frame,
  normalised per feature, searched with brute force at first (a few thousand frames is cheap), a KD-tree or a
  bounding-box hierarchy later.

**Data**: motion matching wants a lot of locomotion: published systems use one to a few hours of mocap; a usable
small one is 10-20 minutes of continuous takes (walks at three speeds, starts, stops, turns of each angle, strafes,
backwards, circles and figure-eights, "dance cards"). For Quiver, **optional** means a small set: **hand-keyed or
lightly captured clips** (a few minutes) for Henry's locomotion only, falling back to the blendspace where the
database has no good match. **Licensing**: Ubisoft La Forge's LAFAN1 dataset is CC BY-NC-ND 4.0, non-commercial
only, so it can be used for experiments, never shipped in a released game, nor used to train anything shipped.
Captures of our own (Rokoko, below) or licensed commercial packs are the way to ship.

## The mocap path

Eugene may get a Rokoko Smartsuit Pro II: an inertial suit, recorded in Rokoko Studio, exported as FBX or BVH.

1. **Record** in Rokoko Studio: the calibration pose Rokoko Studio asks for at the start of every take, long
   continuous takes for locomotion, short takes for gestures; mark takes with what they hold.
2. **Clean up in Studio** what it offers (its filters, foot locking), export **BVH** (or FBX), Y up, centimetres.
3. **Import** into Blender: the add-on's *Import Mocap (BVH)* (Blender's own importer, scale 0.01), or Blender's FBX
   importer for FBX.
4. **Retarget** onto the MDX skeleton's control rig with *Retarget Mocap to Rig* (0.1.3, done): bone names guessed
   for Rokoko and Mixamo naming, a `QuiverRetargetMap` text for fixes, world-space turns from the mocap's rest or a
   calibration frame, each bone first pointed as its mocap bone points (T-pose actor, A-pose rig), hips travel
   scaled by hip height. Tested in Phase 1 on Gus with a baked, renamed copy of his own animation and through a BVH
   file: exact. Not yet tested on a real Rokoko file.
5. **Clean up in Blender** (planned add-on tools):
   - **Root path smoothing**: inertial suits **drift**: the hips' position integrates small errors, so the root
     wanders and slowly rises or sinks over a long take. A tool fits the root's ground path with a smoothing spline
     (or to a straight line or arc the take was meant to follow), pins its height to the floor using foot contacts,
     and redistributes the correction over the take so it is not felt.
   - **Foot contact and foot lock**: contacts are found from the feet's height and speed (below a threshold for a few
     frames), written as `foot` events, and during a contact the foot is locked in place with IK on the leg, its
     position the average over the contact, blending in and out over a few frames. This removes the sliding that
     inertial drift and retargeting to different leg lengths cause.
   - **Trim, loop and tag**: cut takes into clips, make loops by matching ends, put `tag` ranges on long takes for
     motion matching.
6. **Export** as `.mdxanim` (with root motion *From Root Joint* for locomotion; additive for gestures to be played
   over it).

Gus is a bust with no legs: foot locking, locomotion and motion matching need a legged character (Henry) to be
tested on.

## Phase 2: the graph runtime as built

What Phase 2 built, where it differs from the plan above, and how to use it. The sources are `Quake/animgraph.[ch]`
(definition, instance, update, tasks), `Quake/animgraph_compile.c` (the text compiler), `Tools/animgraphc.c` (the
command-line compiler) and `tests/animgraph_test.c`; the engine side is in `Quake/cl_anim.c`.

### Compiled at load, by one C compiler

Graphs are written as `.mdxgraph` text and compiled to the `QMDG` binary (`.mdxgraphc`). The compiler is **C, in
the engine** (not Python in `Tools/` as planned above), and the engine **compiles a `.mdxgraph` as it reads it**;
a `.mdxgraphc` is read as it is. The same compiler is built into the `animgraphc` tool (to check a graph, or to
compile one to ship) and the tests. Why:

- **one implementation**: the engine, the tool and the tests cannot disagree about the language;
- **no Python at run time**, and nothing to forget to re-run: edit the text, `animgraph_reload`, and every instance
  is rebuilt from the parameters game code set, snapped (no restart, no map reload);
- **the binary is always exercised**: the compiler's output goes through the same `AnimGraph_Read` (with all its
  checks) as a shipped `.mdxgraphc`, so every graph used in development tests the reader;
- compiling is cheap (a graph is a few hundred lines at most: well under a millisecond).

`animgraph_set` and the builtin take `progs/gus.mdxgraph`, `progs/gus.mdxgraphc` or `progs/gus` (the text if there
is one, else the binary). A release can ship `.mdxgraphc` only.

    animgraphc progs/gus.mdxgraph progs/gus.mdxgraphc    # compile
    animgraphc -c progs/*.mdxgraph                         # check only: errors as "file: line N: ..."

Graphs are **skeleton-agnostic**: they name clips and masks by joint names, which are resolved against the
entity's `.mdx` when an instance is made (no skeleton hash in the file), so one graph runs on any rig whose clips
it names. The walker demo below is such a rig.

### The `.mdxgraph` language

One statement per line; `#` or `//` comments; names are letters, digits and `_`; everything must be declared before
it is used (so a graph is a tree read top to bottom, and the binary's nodes are in that order).

    graph NAME
    param NAME float|bool|id|vector|target [default]       # a default: a number, true/false, a "name", or x y z
    mask NAME "spec"                                       # Phase 1's mask syntax: "spine1+", "* jaw+=0"
    value NAME = EXPR
    pose NAME = POSE
    machine NAME {
      state STATE POSE [root ignore|extract|drive]
      transition FROM|* -> TO [when EXPR] [over SECONDS] [sync] [match] [smooth] [after SECONDS]
      start STATE
    }
    output POSE

**Values** (`EXPR`): numbers, `true`/`false`, `"names"` (an ID: the name's 24-bit hash, compared exactly),
parameters and values by name, `vec.x` `.y` `.z`; `or and not !`, `== != < <= > >=`, `+ - * /`, unary `-`;
functions `abs min max clamp(x, lo, hi) len(vec) yaw(vec)` (degrees). Bools are 0 and 1.

**Poses** (`POSE`; a pose name, or one in brackets inline):

| Pose | What |
| --- | --- |
| `clip "path" [loop\|once] [rate N\|EXPR]` | a `.mdxanim`; `once` holds the last frame even if the clip loops |
| `blend1d EXPR { X POSE ... } [nosync]` | the two inputs either side of the value, by distance |
| `blend2d EX EY { X Y POSE ... } [nosync]` | a 2D blendspace: triangulated (Delaunay) when compiled; barycentric weights inside a triangle, the nearest point on the hull outside |
| `layer BASE LAYER [weight EXPR] [mask M] [additive]` | Phase 1's layer: blended under the mask, or added (an additive clip) |
| `timescale POSE EXPR` | plays a subtree faster or slower |
| `bind` | the model's bind pose |
| `MACHINE` | a machine is a pose: its active state, or the blend of two during a transition |

**Blends are synchronised** unless `nosync`: the input with the most weight leads, its time advances, and the others
play at the same place on their sync tracks (the clips' `sync` events; a clip with none is one interval), so a walk
and a run put their feet down together whatever their lengths. Weights are computed every frame; inputs with no
weight are not updated or sampled.

**Transitions**: checked in order, the first whose condition holds fires; `*` is any state; `over` is the blend
time (default 0.2 s); `after` is the least time in the source state first (and with no `when`, a transition that
fires when that time is up: a clip played `once` going back); `sync` starts the target at the source's place on
its sync track and keeps it there while blending, `match` at the same fraction of its length; `smooth` eases in and
out. A transition that fires during another one blends from the **cached pose** of the interrupted blend (frozen),
so there is no pop. One transition fires per frame.

**Root motion per state**: `root ignore` (default: the clips' root motion is dropped; gameplay moves the
character and the graph matches the clips to its velocity), `root extract` (the root motion is given to game code,
`animgraph_rootmotion`, which decides) or `root drive` (it moves the entity: scripted moves). During a transition
both states' root motions are blended by weight and the target's mode is used. A graph with no machine gives
`extract`.

**Errors** name the line: `walker.mdxgraph:12: a blend2d needs at least 3 inputs`, `:4: sped is not a parameter
or a value`, `:20: machine body has no state idel`.

### The binary: `QMDG`

As every Quiver binary: a 16-byte header (`QMDG`, version 1, chunk count, flags), chunks of four letters and a
length, padded to four bytes, unknown chunks skipped, names in `STRS`. All records are 32-bit words:

| Chunk | What |
| --- | --- |
| `STRS` | the names (parameters, nodes, states, clip paths, mask specs) |
| `GRPH` | the graph's name and its output pose node |
| `PARM` | parameters: name, type, default x y z |
| `VALU` | value nodes: op, three inputs, a constant |
| `POSE` | pose nodes: type, flags, inputs, clip, mask, values (weight, rate, blend axes), the machine, kids |
| `KIDS` | blend inputs: pose node and position x y |
| `TRIS` | blendspace triangles (three kid indices each) |
| `CLPS` | clip paths |
| `MASK` | masks: name and spec (built per skeleton when an instance is made) |
| `MACH` | machines: name, first state and count, first transition and count, start state |
| `STAT` | states: name, pose node, root mode |
| `TRAN` | transitions: from (or any), to, condition, duration, after, flags |

The reader refuses a file that is short, has a wrong magic or version, a chunk twice, an index out of range, or a
node that uses one after it (so the update never loops), and the tests fuzz it with 20,000 random mutations.

### Definition, instance, tasks

As planned above: the **definition** is the read file, shared by every entity that plays the graph (one per path,
cached); the **instance** is per entity and small: the parameter values, per pose node a clip time or a weight, per
machine its state, transition and times, the cached pose of an interrupted transition. **Update** walks the tree
from the output, active branches only, computes values once a frame, picks states, advances times (a node used in
two places moves on once a frame) and emits **tasks** (`sample`, `blend`, `mask`, `add`, `root`, `cached`,
`bind`); **execute** runs them over a static pool of pose buffers. Events (`foot`, `sound`, `id`) come from the
clips that contribute at least half the pose; face curves from all of them, by weight.

### Using it from Quiverscript and the console

| Builtin | What |
| --- | --- |
| `float animgraph_set(entity e, string graph)` | plays a graph on e in place of its base clip (`""` takes it off); 1 if it plays |
| `float animgraph_param(entity e, string name, float v)` | a float or bool parameter; 1 if the graph has it |
| `float animgraph_paramv(entity e, string name, vector v)` | a vector or target parameter |
| `float animgraph_paramid(entity e, string name, string id)` | an ID parameter, by name |
| `float animgraph_get(entity e, string name)` | a parameter as it is now (navigation's too) |
| `string animgraph_state(entity e, string machine)` | the state a machine is in (`""`: the first machine) |
| `vector animgraph_rootmotion(entity e)` | root motion from `extract` states since last asked, in the world (x, y moved; z the turn in degrees) |

`anim_play` takes a graph off and plays a clip; `anim_layer` still plays over a graph. Console: `animgraph_set
<ent> <graph|none>`, `animgraph_param <ent> <name> <value> [y z]`, `animgraph_info [ent]` (states, weights, clip
times, parameters, which game code set, tasks), `animgraph_reload`, and the cvar **`animgraph_debug 1`**: the same
on screen, live, top left.

The planned names (`anim_graph`, `anim_set`, `anim_setv`, `anim_target`, `anim_trigger`) were changed to the
`animgraph_` prefix to keep them apart from Phase 1's clip builtins. Triggers (one-frame IDs) are not in yet: use
a bool and clear it.

### Navigation's parameters

Every graph gets these from **how the entity moves as the client sees it** (whatever moved it: navigation, game
code, physics, root motion), smoothed over about 0.12 s, teleports ignored, if the graph declares them and **game
code has not set them** (setting one from Quiverscript takes it over for good):

| Parameter | Type | What |
| --- | --- | --- |
| `speed` | float | units a second over the ground |
| `move_x`, `move_y` | float | that velocity in the entity's frame: x ahead, y to its left |
| `move` | vector | both, (x, y, 0): what a directional blendspace reads (`blend2d move.x move.y`) |
| `move_dir` | float | degrees from ahead, + to the left (0 when still) |
| `turn_rate` | float | degrees a second the entity turns, + to the left |

So the graph **matches the clips to the velocity**: a blendspace placed at each clip's own speed gives the clip
whose speed is the entity's, and past the fastest `timescale` plays it faster. Facing is the entity's yaw, apart
from the direction it moves, so walking one way and facing another needs nothing more. (These replace the planned
`move_velocity` and `move_speed` names.)

### Root motion and the server

A `drive` state's root motion is turned into the world by the entity's yaw and accumulated on the client; each server
frame the server moves the entity by it (`SV_Move` against the world, so a step into a wall stops) and turns it. An
`extract` state's is accumulated for `animgraph_rootmotion`. `ignore` drops it. The graph runs on the client, so
this works in local games (Quiver's case), not over a network.

### Saved games

Instances are **not saved**. A save holds, per entity playing a graph, its graph and the parameters game code set
(`ag.g` and `ag.p` lines); a load sets them again once the client is in the game, and the new instance's first
update **snaps**: it fires transitions until the machines settle (up to eight) with no blend, so the character is
in the state its parameters say at once, without a pop. Navigation's parameters come back by themselves from the
movement. A clip time inside a state is not kept (a loop restarts; a `once` move replays): with the sequence state
machines below, scripted moves are re-entered from their state, not mid-clip.

### Demos and previews

- **Gus** (`gus.mdxgraph`): an `idle` / `talking` machine (`talking` set while a line plays; in over 0.4 s, out
  over 0.6 s after at least 0.5 s), talking adding a hand and shoulder gesture over the idle under an upper body
  mask (`gesture` scales it), and a `look` parameter (-1 his right, 1 his left) adding a head and chest turn over
  either state.
- **The walker** (`walker.mdxgraph`): a 23-joint biped made by `walker/make_walker.py` (pelvis, a three-joint spine,
  neck, head, arms to the hands, legs with feet and toes; no relation to Henry's skeleton), with idle, walk
  forward, back, left, right, run and a step aside, with `foot` and `sync` events and root motion. A `blend2d` on
  navigation's `move` picks among them as the test script drives it round a route (forward, back, run, strafes,
  diagonals, backing while turning), `timescale` speeds the run past 150 u/s, and `aside` plays a step aside that
  moves it by root motion (`drive`).
- The test (`anim_graph_test.qs`) and recordings: `previews/phase2_*`.

### Limits of Phase 2

- The graph runs on the client: root `drive` and saves work in local games only (Quiver's case).
- The task pool is static and the update is not thread-safe: graphs run one after another on the main thread.
- No trigger (one-frame) parameters, no graph events (state entered or left) to Quiverscript yet, no model space
  layers; clip events reach sound and the face as in Phase 1.
- A transition interrupted by another blends from the interrupted blend's pose frozen at that moment.
- No IK and no foot locking, so feet can slide where a clip's speed and the velocity differ; the walker's clips are
  procedural and crude.
- A load restarts clip times inside states (see *Saved games*).
- Motion matching and the sequence state machines are design only.

## Phases

| Phase | What | For Henry |
| --- | --- | --- |
| **1 (done)** | `.mdxanim` clips (pose and additive, events, sync, tags, root motion, face curves); reader, sampler, pose blend/add/mask utilities; clips and one masked layer on entities (`anim_play`, `anim_layer`); the add-on's clip export and import, BVH import and retarget; Gus's idle. | The clip data and the blend/mask maths everything else stands on. |
| **2 (done): graph runtime** | Definition and instance, value nodes, the task system, `clip`, `blend1d`, `blend2d` (facing apart from movement), machines and transitions with sync, `layer` (blended or additive) with masks, `timescale`, root motion per state (ignore, extract, drive); the `.mdxgraph` text compiled to `QMDG` at load by C code shared with `animgraphc` and the tests; `animgraph_*` builtins; navigation's parameters; graphs in saved games (rebuilt from parameters); `animgraph_info` and the `animgraph_debug` overlay. Model space layers and triggers are left for later. | Walking ahead, strafing, backing up, side-steps from a blendspace; gestures over walking. Shown on a test biped (Henry has no rig yet). |
| **3: look and attention, timeline v1** | `LookAtChain` (spread, limits, springs); turn-in-place and spin transitions with root motion warping; the attention layer (candidates, scheduler, interrupts, suppression, double-takes, the distraction beat, both modes); the Faceposer grown into the scene timeline (`line`, `face`, `gesture`, `look`, `attention`, `move`, `param`, `event` tracks), the Faceposer camera following the head joint. | Looking back over his shoulder, spinning round, scanning corners and doorways, losing the thread mid-sentence. |
| **4: conversations, IK** | Interruptible conversations (segments, wait or cut, reactions, bridges, the player leaving and rejoining, summaries and timeouts) as a timeline track and builtins; `TwoBoneIK`, `FootLock`, `FollowBone`; ragdoll blending; the add-on's root smoothing and foot contact tools for mocap; clips and graph state in saved games. | Talking while the player does things; feet that stay put on stairs; mocap cleaned up. |
| **5 (optional): motion matching** | The `.mdxmm` builder, the `MotionMatch` node inside the locomotion state, trajectory from gameplay, inertialization; a small hand-keyed or captured clip set. | Locomotion out of data where the blendspace looks mechanical. |

Network play (graph parameters sent to clients rather than poses) is not planned until Quiver needs it: Quiver is
played locally.

## Eugene's decisions

- **Who moves Henry: a mix.** Root motion drives scripted sequences (a side-step into a doorway, a spin, a turn in
  place); navigation and gameplay drive the rest, and the graph matches the clips' speed to the velocity. Root mode
  per state: `ignore`, `extract` or `drive` (Phase 2, built).
- **Save games: rebuilt from parameters.** No instance serialisation: a save holds the graph and the parameters game
  code set; on load the graph snaps to the state they give, with no pop (Phase 2, built). Scripted sequences save
  their state IDs and variables the same way (*Sequence state machines*).
- **VO recording**: short segments with natural pauses left in, plus pools of bridge and rejoin lines (and "where are
  you going") per character, for the distraction beat and interruptible conversations.
- **Henry's skeleton**: a full skeleton later (legs, feet, fingers, a face rig like Gus's). Today's `hev.md5mesh` is a
  static mesh with one joint (`origin`) in a T-pose: 22 meshes, 76,622 triangles, about 9.3 units tall, facing +X
  (about 74 units at scale 8). Until it is rigged, Phase 2 and on are tested on a procedural biped (the walker).

## Open questions for Eugene

- **Mocap rest pose**: what pose do the rigs' rests use (A-pose) and the suit's calibration pose? The retarget handles
  a difference, but a calibration frame in every take helps.
- **Mocap data**: own captures only, or bought packs (check the licence allows shipping)? LAFAN1 only for
  experiments.
- **The characters system**: characters built from parts (docs/characters.md) play `.md5anim` frames by name.
  Should they move to clips and graphs (the `.poses` names becoming clip names), or stay as they are for simple
  NPCs?
- **Henry's rig details**: how many finger joints (a three-joint thumb and two-joint fingers, or a mitten), and does
  he get Gus's face shapes or his own?
