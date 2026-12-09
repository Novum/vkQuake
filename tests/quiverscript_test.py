#!/usr/bin/env python3
"""Exercise script compilation through the actual bundled QuakeC compiler."""
import pathlib
import struct
import subprocess
import sys
import tempfile

compiler = pathlib.Path(sys.argv[1]).resolve()
qcc = pathlib.Path(sys.argv[2]).resolve()
sources = pathlib.Path(sys.argv[3]).resolve()
fixture = pathlib.Path(sys.argv[4]).resolve()

with tempfile.TemporaryDirectory(prefix='quiverscript-test-') as tmp:
    root = pathlib.Path(tmp)
    game = root / 'game'
    def build(script):
        return subprocess.run([compiler, 'build', '--script', script, '--game-dir', game,
                               '--qcc', qcc, '--qc-source', sources],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    result = build(fixture)
    assert result.returncode == 0, result.stdout
    progs = (game / 'progs.dat').read_bytes()
    assert struct.unpack_from('<ii', progs) == (6, 5927)
    # The packaged demo is a system: an ordinary function of an entity and a
    # time, and a registration function that tells the engine about it.
    assert b'\0ripple\0' in progs and b'quiver_ecs_register\0' in progs and b'ecs_system\0' in progs
    generated = (game / 'quiverscript/generated.qc').read_text()
    assert 'void ( entity target , float tick_time ) ripple = {' in generated
    assert 'void ( ) quiver_ecs_register = { ecs_system ( "ripple" , ripple , "RippleMarker" , "" ) ; };' in generated
    assert 'setorigin' in generated and 'sqrt' in generated and 'sin' in generated
    # The node components' example, beside the ripple: a script that names the engine's components without declaring them.
    result = build(fixture.parent / 'node_components.qs')
    assert result.returncode == 0, result.stdout
    generated = (game / 'quiverscript/generated.qc').read_text()
    assert 'NodeJoint = ecs_component ( "NodeJoint" , "fvvffffff" , "joint axis anchor lower upper limited mass damping stop" ) ;' in generated
    assert 'ecs_system ( "creak" , creak , "NodeInteractable NodeJoint NodeBody NodeTransform" , "" ) ;' in generated

    def transpile(text):
        source = root / 'case.qs'
        source.write_text(text)
        output = root / 'case.qc'
        if output.exists():
            output.unlink()
        result = subprocess.run([compiler, 'transpile', source, output], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return result.returncode, result.stdout, output.read_text() if output.exists() else None

    # Systems: the forms a declaration may take.
    code, _, qc = transpile('''
float tally;
system alone(entity e) { tally = tally + 1; }
system both(entity who, float when) with A, B without C, D {
    if (when > 1) { tally = 0; }
}
void helper() { float system = 1; float with = system; tally = with; }
system last(entity e, float t) without Hidden { }
''')
    assert code == 0, _
    assert 'void ( entity e , float quiver_system_time ) alone = {' in qc      # the time is always passed
    assert 'void ( entity who , float when ) both = {' in qc
    assert 'float system = 1 ; float with = system ;' in qc                    # only a declaration at the top is special
    assert ('void ( ) quiver_ecs_register = { ecs_system ( "alone" , alone , "" , "" ) ; '
            'ecs_system ( "both" , both , "A B" , "C D" ) ; ecs_system ( "last" , last , "" , "Hidden" ) ; };') in qc
    # Lines of the script stay where they were, so the compiler's messages point at them.
    assert qc.split('#pragma line(1)\n', 1)[1].split('\n')[4].startswith('if ( when > 1 )')
    # A script without systems registers nothing.
    code, _, qc = transpile('void plain() { }\n')
    assert code == 0 and 'quiver_ecs_register' not in qc
    # What is not a system declaration is said, with its line, and nothing is written.
    for text, message in (
            ('\nsystem (entity e) { }', 'expected: system name'),
            ('system s(float e) { }', 'expected: system name'),
            ('system s() { }', 'expected: system name'),
            ('system s(entity e, vector v) { }', "second parameter is its float time"),
            ('system s(entity e, float t, float u) { }', 'takes an entity and, optionally, a float time'),
            ('system s(entity e) with { }', 'expected a component name'),
            ('system s(entity e) with A, { }', 'expected a component name'),
            ('system s(entity e) with A, A { }', 'named twice'),
            ('system s(entity e) with A without B, B { }', 'named twice'),
            ('system s(entity e) with A without A { }', 'refuses the same one'),
            ('system s(entity e) with A, B, C, D, E, F, G, H, I { }', 'at most 8 components'),
            ('system s(entity e) with A B { }', "expected 'with', 'without' or the system's body"),
            ('system s(entity e) without A with B { }', "expected 'with', 'without' or the system's body"),
            ('system s(entity e);', "expected 'with', 'without' or the system's body"),
            ('system s(entity e) { }\nsystem s(entity e) { }', 'same name'),
            ('system s(entity e) {', 'unterminated function'),
    ):
        code, output, qc = transpile(text)
        assert code != 0 and message in output and qc is None, (text, output)
        assert f'case.qs:{2 if text.startswith(chr(10)) or "same name" == message else 1}:' in output, (text, output)
    code, output, qc = transpile(''.join(f'system s{i}(entity e) {{ }}\n' for i in range(64)))
    assert code == 0 and qc.count('ecs_system (') == 64, output
    code, output, qc = transpile(''.join(f'system s{i}(entity e) {{ }}\n' for i in range(65)))
    assert code != 0 and 'too many systems' in output and 'case.qs:65:' in output and qc is None, output
    # Components: a declaration is a global holding the component's number,
    # and e->Name.field is a call to the builtin for the field's kind.
    code, output, qc = transpile('''
component Spin { float turns; vector axis; entity partner; bool on; }
component Tag { }
float total;
system spin(entity e, float t) with Spin without Tag {
    e->Spin.turns += 1;
    e->Spin.turns = e->Spin.turns * (t + 2);
    e->Spin.axis = '1 2 3';
    e->Spin.axis_z -= e->Spin.axis_x;
    e->Spin.partner = self;
    e->Spin.on = (e->Spin.turns >= 3) && ecs_has(e, Tag);
    total = total + e->Spin.turns / (1 + e->Spin.axis_y);
    if (e->Spin.partner == e) { other->Spin.axis *= 2; }
    vector v = e->Spin.axis;
}
''')
    assert code == 0, output
    body = ' '.join(qc.split())
    assert 'float Spin ; float Tag ;' in body
    for expected in (
            'ecs_set_f ( e , Spin , 0 , ecs_get_f ( e , Spin , 0 ) + ( 1 ) ) ;',
            'ecs_set_f ( e , Spin , 0 , ecs_get_f ( e , Spin , 0 ) * ( t + 2 ) ) ;',
            "ecs_set_v ( e , Spin , 1 , '1 2 3' ) ;",
            'ecs_set_f ( e , Spin , 3 , ecs_get_f ( e , Spin , 3 ) - ( ecs_get_f ( e , Spin , 1 ) ) ) ;',   # a vector's parts are words of their own
            'ecs_set_e ( e , Spin , 4 , self ) ;',
            'ecs_set_f ( e , Spin , 5 , ( ecs_get_f ( e , Spin , 0 ) >= 3 ) && ecs_has ( e , Tag ) ) ;',   # a bool is a float
            'total = total + ecs_get_f ( e , Spin , 0 ) / ( 1 + ecs_get_f ( e , Spin , 2 ) ) ;',
            'if ( ecs_get_e ( e , Spin , 4 ) == e ) { ecs_set_v ( other , Spin , 1 , ecs_get_v ( other , Spin , 1 ) * ( 2 ) ) ; }',
            'vector v = ecs_get_v ( e , Spin , 1 ) ;',
            # Components are declared to the engine before the systems that ask for them.
            # with the names of their fields, by which a map's node document gives an entity one.
            'void ( ) quiver_ecs_register = { Spin = ecs_component ( "Spin" , "fvef" , "turns axis partner on" ) ; Tag = ecs_component ( "Tag" , "" , "" ) ; '
            'ecs_system ( "spin" , spin , "Spin" , "Tag" ) ; };',
    ):
        assert expected in body, (expected, body)
    # A script with only components still registers them.
    code, output, qc = transpile('component Lone { float x; }\n')
    assert code == 0 and 'quiver_ecs_register = { Lone = ecs_component ( "Lone" , "f" , "x" ) ; };' in qc
    for text, message, line in (
            ('component { float x; }', 'expected: component Name { fields }', 1),
            ('component A;', 'expected: component Name { fields }', 1),
            ('component A { int s; }', 'fields are float, bool, vector, entity or string', 1),
            ('component NodeJoint { float joint; }', "one of the engine's node components", 1),
            ('component A {\n float x\n}', 'expected: type name; in a component', 2),
            ('component A { float x, y; }', 'expected: type name; in a component', 1),
            ('component A { float x; float x; }', 'same name', 1),
            ('component A { vector v; float v_y; }', 'same name', 1),
            ('component A { float x;', 'unterminated component', 1),
            ('component A { }\ncomponent A { }', 'two components have the same name', 2),
            ('component A { ' + ' '.join(f'float f{i};' for i in range(33)) + ' }', 'at most 32 fields', 1),
            ('component A { float x; }\nvoid f(entity e) { e->B.x = 1; }', 'expected: entity->Component.field', 2),
            ('component A { float x; }\nvoid f(entity e) { e->A.y = 1; }', 'no such field', 2),
            ('component A { float x; }\nvoid f(entity e) { e->A = 1; }', 'expected: entity->Component.field', 2),
            ('component A { float x; }\nvoid f(entity e) { e.enemy->A.x = 1; }', "the entity before '->' must be a single name", 2),
            ('component A { float x; }\nvoid f(entity e) { (e)->A.x = 1; }', "the entity before '->' must be a single name", 2),
            ('component A { float x; }\nvoid f(entity e) { e->A.x++; }', 'use += 1 or -= 1', 2),
            ('component A { float x; }\nvoid f(entity e) { e->A.x = e->A.x = 1; }', "one assignment to a component's field in a statement", 2),
            ('component A { float x; }\nvoid f(entity e) { if (e->A.x = 1) { } }', "is a statement of its own", 2),
            ('component A { float x; }\nvoid f(entity e) { e->A.x = 1 }', "expected ';' after an assignment to a component's field", 2),
            ('component A { float x; }\nvoid f(entity e) {\n e->A.x = 1', 'unterminated function body', 3),
    ):
        code, output, qc = transpile(text)
        assert code != 0 and message in output and qc is None and f'case.qs:{line}:' in output, (text, output)
    code, output, qc = transpile(''.join(f'component C{i} {{ }}\n' for i in range(32)))
    assert code == 0 and qc.count('ecs_component (') == 32, output
    code, output, qc = transpile(''.join(f'component C{i} {{ }}\n' for i in range(33)))
    assert code != 0 and 'too many components' in output and 'case.qs:33:' in output, output
    # A string field is a word holding the string, as an entity's string field does.
    code, output, qc = transpile('component Sign { string text; float lit; }\nvoid f(entity e) { e->Sign.text = "open"; e.netname = e->Sign.text; }')
    body = ' '.join(qc.split()) if qc else ''
    assert code == 0 and 'Sign = ecs_component ( "Sign" , "sf" , "text lit" ) ;' in body and \
        'ecs_set_s ( e , Sign , 0 , "open" ) ; e . netname = ecs_get_s ( e , Sign , 0 ) ;' in body, output + body
    # The engine's node components are known by name without being declared: a global for each one the script
    # names, declared to the engine after the script's own, with the fields the engine has.
    code, output, qc = transpile('component Mine { float x; }\n'
                                 'system s(entity e) with NodeInteractable, NodeJoint without Mine { e.health = e->NodeJoint.axis_z; '
                                 'e.netname = e->NodeInteractable.prompt; if (ecs_has(e, NodeBody)) { e->NodeJoint.mass = 2; } }')
    body = ' '.join(qc.split()) if qc else ''
    head = qc.split('#pragma line(1)', 1)[0] if qc else ''
    assert code == 0 and 'float NodeInteractable;' in head and 'float NodeJoint;' in head and 'float NodeBody;' in head and \
        'NodeModel' not in qc, output + head
    for expected in ('e . health = ecs_get_f ( e , NodeJoint , 3 ) ;', 'e . netname = ecs_get_s ( e , NodeInteractable , 1 ) ;',
                     'ecs_set_f ( e , NodeJoint , 10 , 2 ) ;',
                     'quiver_ecs_register = { Mine = ecs_component ( "Mine" , "f" , "x" ) ; '
                     'NodeInteractable = ecs_component ( "NodeInteractable" , "ssf" , "kind prompt strength" ) ; '
                     'NodeJoint = ecs_component ( "NodeJoint" , "fvvffffff" , "joint axis anchor lower upper limited mass damping stop" ) ; '
                     'NodeBody = ecs_component ( "NodeBody" , "ffvvvv" , "body state pivot axis mins maxs" ) ; '
                     'ecs_system ( "s" , s , "NodeInteractable NodeJoint" , "Mine" ) ; };'):
        assert expected in body, (expected, body)
    # They are not among the 32 a script may declare.
    code, output, qc = transpile(''.join(f'component C{i} {{ }}\n' for i in range(32)) + 'system s(entity e) with NodeTransform, NodeModel { }\n')
    assert code == 0 and qc.count('ecs_component (') == 34, output
    # Parentheses inside the value assigned do not end it early.
    code, output, qc = transpile('component A { float x; vector v; }\nvoid f(entity e) { e->A.x = (1 + (2 * e->A.x)) * 3; e->A.v_x = 4; }')
    assert code == 0 and 'ecs_set_f ( e , A , 0 , ( 1 + ( 2 * ecs_get_f ( e , A , 0 ) ) ) * 3 ) ; ecs_set_f ( e , A , 1 , 4 ) ;' in ' '.join(qc.split()), qc

    # What the game remembers: $name is a number kept by name, read and assigned, and "on name" is what the game
    # does when a dialogue file tells it of something.
    code, output, qc = transpile('''
float seen;
on greeted {
    $trust += 2;
    $visits = $visits + 1;
    if ($trust >= 4 && $visits > 1) { seen = $trust * 2; }
    $doubt -= (1 + $trust);
    $half /= 2;
    sprint(self, "hello");
}
void plain(entity p) { $met = 1; dialogue_start(p, world, "ada", ""); if (dialogue_active(p)) { dialogue_end(p); } }
''')
    assert code == 0, output
    body = ' '.join(qc.split('#pragma line(1)\n', 1)[1].split())
    for expected in (
            'void ( ) quiver_on_greeted = {',
            'story_set ( "trust" , story_get ( "trust" ) + ( 2 ) ) ;',
            'story_set ( "visits" , story_get ( "visits" ) + 1 ) ;',
            'if ( story_get ( "trust" ) >= 4 && story_get ( "visits" ) > 1 ) { seen = story_get ( "trust" ) * 2 ; }',
            'story_set ( "doubt" , story_get ( "doubt" ) - ( ( 1 + story_get ( "trust" ) ) ) ) ;',
            'story_set ( "half" , story_get ( "half" ) / ( 2 ) ) ;',
            'story_set ( "met" , 1 ) ;',
            'dialogue_start ( p , world , "ada" , "" ) ;'):
        assert expected in body, (expected, body)
    assert 'float(string name) story_get = #0;' in qc and 'dialogue_start = #0;' in qc
    # The handler's lines stay where they were.
    assert qc.split('#pragma line(1)\n', 1)[1].split('\n')[3].strip().startswith('story_set ( "trust"')
    for text, message, line in (
            ('float x = $a;', 'a number the game remembers is used inside a function', 1),
            ('void f() { $a++; }', 'use += 1 or -= 1 on a number the game remembers', 1),
            ('void f() {\n $a = $b = 1; }', 'one assignment to a component\'s field or a remembered number in a statement', 2),
            ('on { }', 'expected a typed function or global declaration', 1),
            ('on greeted;', 'expected: on name { what to do }', 1),
            ('void f() { float x = $; }', 'invalid character', 1)):
        code, output, qc = transpile(text)
        assert code != 0 and message in output and qc is None and f'case.qs:{line}:' in output, (text, output)
    # What goes into the next level: a persist variable is an ordinary global to the code that uses it, the engine is
    # handed each as a level is left, and each is taken back as the game code is loaded; a persist component is
    # marked to stay on players. A global with a value to begin with is a variable to the QuakeC compiler, not a
    # constant a saved game would leave out.
    code, output, qc = transpile('''
persist float day = 1;
persist string from = "home";
persist vector spot;
persist bool told;
float speed = 320;
float bare;
persist component Purse { float coins; entity friend; }
component Hat { }
void next() { day += 1; told = true; from = "there"; }
''')
    assert code == 0, output
    body = ' '.join(qc.split('#pragma line(1)\n', 1)[1].split())
    for expected in (
            'var float day = 1 ; var string from = "home" ; var vector spot ; var float told ; var float speed = 320 ; float bare ;',
            'void ( ) next = { day += 1 ; told = 1 ; from = "there" ; };',
            'void ( ) quiver_persist_save = { persist_put_f ( "day" , day ) ; persist_put_s ( "from" , from ) ; persist_put_v ( "spot" , spot ) ; '
            'persist_put_f ( "told" , told ) ; };',
            'void ( ) quiver_ecs_register = { day = persist_get_f ( "day" , day ) ; from = persist_get_s ( "from" , from ) ; '
            'spot = persist_get_v ( "spot" , spot ) ; told = persist_get_f ( "told" , told ) ; '
            'Purse = ecs_component ( "Purse" , "fe" , "coins friend" ) ; persist_component ( Purse ) ; Hat = ecs_component ( "Hat" , "" , "" ) ; };'):
        assert expected in body, (expected, body)
    assert 'void(float component) persist_component = #0;' in qc and 'string(string name, string otherwise) persist_get_s = #0;' in qc
    # Nothing is written for a script that keeps nothing.
    code, output, qc = transpile('float x;\nvoid f() { x = 1; }')
    assert code == 0 and 'quiver_persist_save' not in qc and 'quiver_ecs_register' not in qc, qc
    for text, message, line in (
            ('persist entity who;', 'an entity does not go to the next level', 1),
            ('persist float a, b;', 'a persist declaration is one variable', 1),
            ('persist float a;\npersist float a;', 'two persist variables have the same name', 2),
            ('persist void f() { }', 'expected: persist float, bool, vector or string name', 1),
            ('persist float a = b(1);', 'a persist variable begins as a plain value', 1),
            ('persist float;', 'expected: persist type name;', 1),
            ('persist float a', 'expected: persist type name;', 1),
            ('void f() { persist float a; }', '', 1)):
        code, output, qc = transpile(text)
        if not message:
            continue  # inside a function `persist` is only a name: what the QuakeC compiler makes of it is its affair
        assert code != 0 and message in output and qc is None and f'case.qs:{line}:' in output, (text, output)
    code, output, qc = transpile(''.join(f'persist float v{i};\n' for i in range(257)))
    assert code != 0 and 'too many persist variables' in output and 'case.qs:257:' in output, output
    features = root / 'features.qs'
    features.write_text('''
float helper(float value) { return value * 2; }
void quiver_ripple_tick(entity target, float tick_time) {
    vector position = target.origin;
    float count = 0;
    bool enabled = true;
    string label = "ripple";
    while (count < 2) { count = count + 1; }
    for (count = 0; count < 2; count = count + 1) { position_z = helper(count); }
    if (enabled && label != "") { position_z = helper(tick_time); }
    setorigin(target, position);
}
''')
    result = build(features)
    assert result.returncode == 0, result.stdout
    progs = (game / 'progs.dat').read_bytes()
    # A semantic failure must not replace the last usable package.
    broken = root / 'bad.qs'
    broken.write_text('void broken() {\n  float value = "bad";\n}\n')
    result = build(broken)
    assert result.returncode != 0, result.stdout
    assert str(broken) in result.stdout, result.stdout
    assert (game / 'progs.dat').read_bytes() == progs
    broken.write_text('void broken() {\n  float x = 2;\n')
    result = build(broken)
    assert result.returncode != 0 and 'unterminated function' in result.stdout, result.stdout
    assert (game / 'progs.dat').read_bytes() == progs
    broken.write_text('void broken() {\n  switch (1) {}\n}\n')
    result = build(broken)
    assert result.returncode != 0 and 'unsupported QuiverScript construct' in result.stdout, result.stdout
    assert (game / 'progs.dat').read_bytes() == progs
print('PASS: QuiverScript transpilation, QuakeC compilation, diagnostics and atomic package')
