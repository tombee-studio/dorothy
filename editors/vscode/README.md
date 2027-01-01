# Dorothy & Munchkin Language Support for Visual Studio Code

Visual Studio Code extension providing syntax highlighting, bracket matching, indentation rules, and language configurations for the **Dorothy** programming language (`.dorothy`) and the **Munchkin** scripting language (`.mck`).

---

## Features

- **Syntax Highlighting**:
  - Keywords (`if`, `else`, `while`, `for`, `return`, `var`, `let`, `func`, `struct`, `class`, `trait`, `impl`, `any`, `as`, `constructor`, `import`, `null`, `this`, `weak`), with the removed `abstract`, `override` and `super` marked as errors
  - Specs (`spec`, `spec flow` with `initial` / `terminal`, `spec relation` with `by` / `invariant unique` / `in`, `stereotype`, `uses only`, `used only by`, `writes`, `exposes only`, `requires`, `ensures`, `invariant`, `example`, `expect`), `old` / `result` inside `ensures`, and `forall i in 0..n :` / `exists i in 0..n :`
  - Primitive Types (`int`, `long`, `char`, `float`, `double`, `string`, `String`, `pointer`) & User-defined Classes/Structs/Traits
  - String & Character Literals with escape sequence formatting (`\n`, `\t`, `\r`, `\"`, `\\`, etc.)
  - Function Declarations, Constructors, Method Invocations
  - Type annotations (`: Type`, `-> Type`, `Type?`, `Type[N]`)
  - Arithmetic, Logical, Comparison, Null-safe, and Arrow operators (`->`, `==`, `!=`, `<=`, `>=`, `==>`, `?`, etc.)
  - C Library (`printf`, `puts`, `print_int`, etc.) and SDL2 / Glinda Framework built-in symbols
- **Code Snippets & Autocompletion**:
  - **Imports**: `import`, `import-stdio`, `import-string`, `import-sdl2`, `import-glinda`, `import-dorothy`
  - **Glinda Framework**: `glinda-app`, `glinda-component`, `glinda-entity`, `glinda-get-component`, `glinda-draw-rect`
  - **SDL2 Library**: `sdl-init`, `sdl-create-window-renderer`, `sdl-poll-event`, `sdl-keyboard-state`, `sdl-set-color`, `sdl-clear`, `sdl-present`, `sdl-delay`
  - **C Standard Library**: `printf`, `puts`, `strlen`, `strcmp`, `malloc`, `free`, `exit`
  - **Language Constructs**: `main`, `func`, `func-return`, `let`, `var`, `weak`, `class`, `struct`, `impl`, `trait`, `trait-default`, `impl-trait`, `as`, `if`, `ifelse`, `while`, `for`
  - **Specs**: `spec-class`, `spec-struct`, `spec-trait`, `spec-impl`, `spec-func`, `spec-flow`, `spec-relation`, `unique`, `stereotype`, `stereotype-for`, `requires`, `ensures`, `ensures-cases`, `forall`, `exists`, `invariant`, `uses`, `used`, `var-none`, `writes`, `exposes`, `example`, `expect`
- **Language Configurations**:
  - Comment toggling (`//` for line comment, `/* ... */` for block comment)
  - Auto-closing pairs and surrounding pairs for brackets `{}`, `[]`, `()`, and quotes `""`, `''`
  - Smart indentation rules for braces `{ ... }`
- **Jump from a spec to its implementation**: in a `.spec.dorothy` file, `Ctrl`+click (`Cmd`+click on macOS) a name, or press `F12`

#### Jumping from a spec

| Name in the spec | Where it goes |
| --- | --- |
| `spec func f(...)` | The function `f` |
| `func m(...)` in `spec class T` or `spec struct T`, or `m` in `exposes only` | The method in `impl T` |
| `constructor` in `spec class T` or `spec struct T` | The constructor of `T` |
| `var x` in `spec class T` or `spec struct T` | The property in the `class` / `struct` |
| `func m(...)` in `spec trait A` | Every `impl A for ...` that writes `m`, and the default in the trait. VS Code lists them when there are several |
| `func m(...)` in `spec impl A for T` | The method in that `impl`, or the default in the trait |
| `T` in `spec class T` or `spec struct T` | `impl T`, or the `class` / `struct` when there is none |
| `A` in `spec trait A` | The trait |
| `spec impl A for T`, or `impl A` in `exposes only` | `impl A for T` |

- When the same name exists in several programs, the files connected to the spec by `import` are used. If nothing imports the spec yet, the whole open folder is searched.
- Nothing happens on a name that is not implemented yet.

### Munchkin (`.mck`)

- **Syntax Highlighting**:
  - Top-level declarations (`ui`, `entity`, `prefab`, `scenario`, `func`) and their names
  - UI widgets (`panel`, `box`, `vstack`, `hstack`, `label`, `button`, `progress_bar`, `spacer`, `image`) and node names, plus host-registered widgets written as `<widget> <name> {`
  - `component` / `use` with Glinda component names (`Transform`, `RectRenderer`, ...)
  - Commands and event triggers with typed parameters: `command say(text: string)`, `on hit(target: brick, n: number = 1)`, `on start`, `on update(dt)`, `on click`, `on "event_name"`, `when (...)`, `emit`
  - `@` commands — the Glinda standard set (`@wait`, `@wait_event`, `@wait_signal`, `@wait_until`, `@tween`, `@show_ui`, `@hide_ui`, `@spawn`, `@destroy`, `@stop_timeline`, ...) and any custom command
  - Block properties (`pos:`, `text:`, `tag:` ...) and named arguments (`to: 160`, `duration: 40`)
  - Standard functions (`key_down`, `collides`, `count_tag`, `abs`, `min`, `max`, `clamp`, `rgb`, `rgba`), easing names (`ease_*`)
  - Dot paths (`this.Transform.x`, `ui.<ui>.<node>.<prop>`), `var` / `let` with `int` / `float` / `number` / `string` / `bool`
  - Strings with `\"` `\\` `\n` `\t` `\r` escapes, `//` and `#` line comments, compound assignment operators
- **Code Snippets & Autocompletion** (type the first letters, then `Tab` moves between the fields):
  - **`@` commands**: `@wait`, `@wait_event`, `@wait_signal`, `@wait_until`, `@emit`, `@focus`, `@unfocus`, `@stop_timeline`, `@next_script`, `@tween`, `@show_ui`, `@hide_ui`, `@spawn`, `@destroy`
  - **Your own commands**: every `command <name>(...)` (and the older `on command_<name>`) in the open folder is offered as `@<name>`, with fields for the arguments it needs and the `//` comment above it as its description
  - **Blocks**: `ui`, `scenario`, `entity`, `prefab`, `component-transform`, `component-rect`
  - **Handlers**: `on`, `on-start`, `on-update`, `on-click`, `command`, `when`
  - **Widgets**: `panel`, `box`, `vstack`, `hstack`, `label`, `button`, `progress_bar`
  - **Statements**: `var`, `if`, `ifelse`, `while`, `for`
  - **Functions**: `emit`, `key_down`, `collides`, `count_tag`, `clamp`, `abs`, `event_count`, `arg`, `arg_text`, `arg_number`, `arg_count`
- **Language Configurations**: `//` comment toggling, bracket matching, auto-closing pairs, brace indentation
- **Sequence Diagrams**: hover an `on …` line to see what that event does, in order, across every `.mck` file in the open folder

#### Sequence diagrams

- Hover an `on …` / `when (…)` line, or an `@command` defined in `.mck` as `command <name>(...)` or `on command_<name>`.
- For large diagrams, click 「横に大きく表示する」 in the hover or the button at the top right of the editor. The side view follows the text cursor and reflects unsaved edits.

| In the diagram | Meaning |
| --- | --- |
| Filled arrowhead | A command call or a value change |
| Orange arrow, open head | An event. The receiver runs as its own flow; the sender does not wait |
| Blue dashed arrow | `@wait…`: the flow stops here until it happens |
| Gray dashed arrow | Return from a `command …` |
| `opt` / `alt` / `loop` | `if` / `if … else` / `while` and `for` |
| Dorothy | Commands that are not defined in `.mck` |

- Diagrams are built from the source, not from a run. For names decided at run time, such as `@emit "examine_" + target`, every matching handler is shown.
- Function calls inside expressions and assignments to local `var`s are left out. Handlers started by `emit` are not expanded; hover them to see their contents.
- `mckSequence.depth` (default 1) sets how many levels of `command …` are expanded.
- Some conventions come from The Snowshed: `@record` → `@wait_examine`, `@play_from` → `@wait_hear`, `on press_…`, and a `rules` list in `settings.mck` that limits which files in `rules/` are used.
- Tests: `npm test` in `editors/vscode`.

---

## Installation

### Option 1: Direct Link to VS Code Extensions (Recommended for Local Dev)

Run the following command from the root of the `dorothy` repository:

```sh
make vscode
```

Or manually create a symlink / copy to your VS Code extensions folder:

```sh
# macOS / Linux
mkdir -p ~/.vscode/extensions
ln -sfn "$(pwd)/editors/vscode" ~/.vscode/extensions/dorothy-vscode

# Windows (Command Prompt as Admin or PowerShell)
# cmd /c mklink /D "%USERPROFILE%\.vscode\extensions\dorothy-vscode" "%CD%\editors\vscode"
```

After creating the link, reload or restart Visual Studio Code (`Cmd+Shift+P` -> `Developer: Reload Window`).

### Option 2: Package with `vsce`

If you have `@vscode/vsce` installed:

```sh
cd editors/vscode
npx @vscode/vsce package
code --install-extension dorothy-vscode-0.1.0.vsix
```

---

## License

MIT License
