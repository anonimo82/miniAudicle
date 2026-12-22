# Code assistance in miniAudicle for Qt

The editor can suggest ChucK types and members, show function signatures and report a compiler error before you add a shred. You can try it with the audio VM stopped. This guide applies to the Qt editor. The native Cocoa editor has a separate implementation.

## Try it in a new tab

```chuck
fun void tune(SinOsc voice, float hz)
{
    hz => voice.freq;
}

SinOsc voices[2];
tune(voices[0], 440);
```

1. Inside the function, type `voice.` on a new line. The list includes `freq` inherited from `Osc`. Press Escape to dismiss the list.
2. After the array declaration, type `voices[0].fr`. Press Tab to accept the selected name.
3. Type `tune(` to see the signature. A comma advances the highlighted parameter in a simple call.
4. Type `100::` for duration units. Type `me.` for shred methods.
5. Temporarily change `voice.freq` to `voice.unknown`. Pause for about a second. Hover over the marked line or press F8 to read the compiler message. Editing the code clears the previous result.

## Editor commands

Right-click the editor to see the available commands. Shortcuts apply while the editor has focus.

| Shortcut | Action |
| --- | --- |
| Ctrl+Space | Request completion at the cursor. Automatic suggestions also appear after two identifier characters or a dot. |
| F12 | Jump to a recognized declaration in this document or an imported local source file. |
| Ctrl+Shift+O | List classes, functions and methods in source order. Choose one to jump to it. |
| Shift+F12 | List matching words in the current document, excluding comments and strings. Identical names in different scopes are included. |
| F8 | Move to the first reported compiler error and display its message. |

Hover over a recognized name for its declared type, signatures or documentation supplied by ChucK or the plugin. Some APIs supply no description.

Under **Code Assistance**, you can switch **Live Diagnostics** off or enable **Insert Parentheses on Completion**. Both settings apply to the current editor until you close it. Parenthesis insertion defaults to off. When enabled, accepting a callable name inserts an empty pair and places the cursor inside it. **Insert Snippet** provides an oscillator, a time loop and a function. A snippet replaces the current selection and can be undone in one step.

## Modules and search paths

Enable ChuGins in Preferences. Add only directories and files you trust. Native plugins run in a separate process with the same permissions as miniAudicle. A separate process can contain crashes but provides no security sandbox. Loading a plugin may run its initialization code, including during automatic checks. The editor never runs the document as a shred.

For a sibling Linux build of the multimedia plugins, add the absolute path of `../chuck/build/multimedia-linux/install/chugins` to the ChuGin search paths. The selected folder must contain Linux binaries compatible with the embedded ChucK version. Building miniAudicle alone does not build these plugins.

```chuck
@import "AudioIO"
AudioIO.channels("example.wav") => int channels;
```

Type the opening quote after `@import` for filenames. Both `"AudioIO"` and `"AudioIO.chug"` work for indexing. After a short pause, type `AudioIO.` to see its static methods. The example needs a real audio file only if you execute it.

* ChucK loads its system plugins and individually configured native files when indexing is enabled. Quoted native imports are matched against configured user and package directories. The filename menu lists immediate directory entries.
* For local source imports, save your document next to a file such as `Lead.ck` that defines `public class Lead`. After `@import "Lead.ck"`, type `Lead synth;` and then `synth.`. The editor follows quoted local imports recursively, relative to each importing file. Unsaved documents use the working directory. Save imported files to refresh their symbols and diagnostics.

### Navigate a dependency chain

Save these three files in one directory. Start with `Lead.ck`.

```chuck
public class Lead
{
    fun void play() { 100::ms => now; }
}
```

In `Voice.ck`, import the base class.

```chuck
@import "Lead.ck"
public class Voice extends Lead {}
```

In `main.ck`, use the inherited method.

```chuck
@import "Voice.ck"
Voice v;
v.play();
```

Press F12 on `Voice` in the declaration to open `Voice.ck`, or on `play` to open its definition in `Lead.ck`. The editor reuses an existing tab and preserves unsaved edits. The target position comes from the saved file, so an unsaved change can shift the destination. Lockdown mode prevents opening another file through this command.

Try replacing `play` with `missing` in the call. The compiler marks the error in `main.ck`. If a dependency itself has an error, the editor marks the corresponding import line in `main.ck`. Press F8 to see the dependency path and location. A circular dependency also marks the import line.

The editor reads local files under the main document directory, checking canonical paths. To keep background work bounded, the resolver accepts up to 1 MiB per dependency, 4 MiB total, 256 import directives and a maximum active path depth of 32 files. Repeated dependencies are loaded once. Imports outside this tree, unsupported syntax and over-limit dependencies can leave the outline incomplete and suppress diagnostics.
* A watched native plugin change schedules a refresh. After moving a library, updating system plugins or changing search paths, edit the document to refresh it. Restart the application if a cached system index still describes an older build.

## Completion after overloaded calls

The editor uses the number of arguments and their known types to select the return type of an overloaded function or method. Try these declarations in a new tab.

```chuck
fun Event pick(int n) { Event e; return e; }
fun SinOsc pick(float n) { SinOsc s; return s; }
```

Type `pick(1).` to see Event members such as `signal`, or `pick(1.5).` for oscillator members such as `freq`. Declared variables and simple integer, decimal and string literals participate in matching. An exact match takes precedence over conversion from int to float. When equally good candidates return different types, the editor withholds member suggestions until it can distinguish them.

## Limits

The outline recognizes common brace scopes, parameters, simple declarations, inherited members, indexed arrays, simple call chains and some `auto` declarations such as `new SinOsc @=> auto voice;`. It can miss declarations in complex control flow, implicit conversions between related classes, nested expressions and multidimensional arrays. The editor does not model the live VM or infer all valid ChucK connections.

Live diagnostics report one source location at a time. Checks skip buffers over 1 MiB and imports that cannot be handled by the isolated compiler, such as unresolved native modules. A literal `@import` inside a string can also suppress the check. A missing underline does not guarantee a successful build. Code depending on other running shreds may produce a diagnostic in isolation. Use the VM and Console Monitor to verify execution.

## Implementation and tests

* `src/qt/mACompletion.cpp` uses ChucK namespaces, function signatures and documentation to build an API index. The editor keeps up to 16 indexes in memory. A 300 ms debounce groups edits. Scans time out after 15 seconds and fall back to built-in types on worker failure.
* `src/qt/mACompletionContext.h` builds an outline from masked source text, preserving offsets for navigation. It tolerates incomplete input. The compiler remains responsible for type checking.
* `src/qt/main.cpp` dispatches the internal `--completion-index` worker before GUI startup. The worker receives a JSON request via standard input. For diagnostics the editor waits 850 ms, removes recognized directives while preserving source line numbers and sends the saved source snapshots in dependency order. The worker calls `importCode()` for the dependencies and `compileCode()` for the document without running the resulting code. It rejects any remaining import directive. Checks time out after 10 seconds. New edits invalidate pending checks.
* `test/completion/editor.cpp` exercises QScintilla offscreen with temporary preferences, including inherited definition targets, dependency diagnostics, file changes and cycles. The Linux target requires Qt 6 Test and the normal build dependencies.

Run from the repository root with Qt 6 qmake available.

```sh
cd src
make linux
make -f ../test/completion/Makefile check-completion
make -f ../test/completion/Makefile check-completion \
  CHUGIN_DIR="$(realpath ../../chuck/build/multimedia-linux/install/chugins)"
```

The last command additionally tests AudioIO. For a manual check, run `./miniAudicle` from `src`, try the examples above and confirm the Console Monitor receives no output from the document until you explicitly run it.
