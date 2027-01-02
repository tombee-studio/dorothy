# Dorothy

**D**orothy: **O**beys **R**ules **O**f **T**ypes, **H**onors **Y**our specs

A modern programming language with strong typing and built-in [design specifications](#design-specifications-spec): you write what a type or function may do in a `spec`, and the compiler checks that the code follows it. Dorothy compiles to a custom bytecode VM or LLVM IR, and features Null-safety, reference-counted object lifecycle (ARC), and the Glinda ECS Game Framework.

## Prerequisites

- g++ (C++17 or later)
- clang (for LLVM IR compilation)
- make
- sdl2 (optional, required for Glinda Framework / 2D games)
- sdl2_ttf (optional, required for the text modules of the Glinda Framework, and for `make test`)
- OpenGL (optional, required for 3D on the GPU with the Glinda Framework, and for `make test`)

## Installation

On Windows, see [Windows](#windows). On macOS and Linux, clone this repository and run:

```sh
git clone https://github.com/tombee-studio/dorothy.git
cd dorothy
mkdir -p Lib obj dist
make cli
```

`make cli` builds the library, links the CLI binary, and installs it to `/usr/local/bin/dorothy`.

To build without installing:

```sh
make lib
g++ --std=c++17 -o dist/dorothy cli/main.cpp Lib/libdorothy.a
```

### Windows

Each [release](https://github.com/tombee-studio/dorothy/releases) has a prebuilt `dorothy-windows.exe`. Use v0.0.6 or later: the earlier ones need MinGW DLLs that are not included, and may not start.

1. Download the latest release in PowerShell:

    ```powershell
    New-Item -ItemType Directory -Force "$HOME\dorothy\bin"
    Invoke-WebRequest "https://github.com/tombee-studio/dorothy/releases/latest/download/dorothy-windows.exe" -OutFile "$HOME\dorothy\bin\dorothy.exe"
    ```

2. Install clang, which `dorothy check`, C header imports and native binaries need. With [MSYS2](https://www.msys2.org/), run this in its UCRT64 shell:

    ```sh
    pacman -S mingw-w64-ucrt-x86_64-clang
    ```

3. Add both to your `PATH` (change `C:\msys64` if MSYS2 is installed elsewhere):

    ```powershell
    [Environment]::SetEnvironmentVariable("Path", [Environment]::GetEnvironmentVariable("Path", "User") + ";$HOME\dorothy\bin;C:\msys64\ucrt64\bin", "User")
    ```

4. Open a new terminal, as terminals that are already open keep the old `PATH`. Then compile and run a program:

    ```powershell
    cmd /c "dorothy --emit-llvm hello.dorothy > hello.ll"
    clang -Wno-override-module hello.ll -o hello.exe
    .\hello.exe
    ```

    `cmd /c` matters in Windows PowerShell 5.1, whose own `>` can write UTF-16, which clang cannot read.

The release holds only the compiler. To use the Glinda or Munchkin framework, clone this repository as well and import the files from `frameworks/`.

## Usage

`dorothy --help` lists the commands and options. A command takes one input file.

`dorothy --version` (or `-v`) prints the version, such as `dorothy 0.0.8`. A build that is not from a release prints `dorothy dev`.

### Run on the built-in VM

```sh
dorothy script.txt
```

The exit code of the process is the return value of `main()`, which must be a number. To read the
arguments of the command line, write `func main(argc: int, argv: pointer<string>) -> int`; `main()` cannot
have other parameters.

### Emit LLVM IR & Compile to Native Binary

```sh
dorothy --emit-llvm script.txt > out.ll
clang -o program out.ll -lm
./program
```

Or run directly in a pipeline:

```sh
dorothy --emit-llvm script.txt | clang -x ir - -o program -lm
./program
```

### Build an executable for a target

`-t` (or `--target`) builds an executable for `win`, `linux` or `macos` in the current directory:

```sh
dorothy -t linux script.txt
./script
```

It needs the linker, C headers and libraries of that target (for `win`, `llc` and MinGW-w64). Libraries that the program uses are linked automatically:

| The program uses | Windows | Linux | macOS |
| :--- | :--- | :--- | :--- |
| SDL2 | `-lmingw32 -lSDL2main -lSDL2` | `sdl2-config --libs` | `sdl2-config --libs` |
| SDL2_ttf | `-lSDL2_ttf` | `-lSDL2_ttf` | `-lSDL2_ttf` |
| The C math library (also for `%` of real numbers) | | `-lm` | `-lm` |
| OpenGL | `-lopengl32` | `-lGL` | `-framework OpenGL` |

OpenGL is linked when the program calls a function named like `glClear` that it does not define itself. Write `import "GL/gl.h";` for every target: for macOS, `dorothy` reads `OpenGL/gl.h` instead. With `--emit-llvm`, add the library to the `clang` command yourself.

Functions newer than OpenGL 1.1 are not in `GL/gl.h` on every system. Import them by name, as in `import glCreateShader;`. Linux and macOS link them; for Windows, `dorothy` adds code that asks the driver for them when they are called, and returns 0 if there is none. Pass only integers and pointers to them (`glUniform4fv`, not `glUniform1f`), and keep results in an `int`.

---

## Language Reference

Every class, struct and function except `main` needs a [`spec`](#design-specifications-spec) in a `.spec.dorothy` file. The snippets below leave it out to stay short.

### Hello World

Dorothy supports standard C library functions (such as `puts`, `printf`) and native `string` types:

```dorothy
import "stdio.h";

func main() {
    let msg: string = "Hello, Dorothy!";
    puts(msg);
    return 0;
}
```

### Variables and Constants (`let` and `var`)

Dorothy distinguishes between mutable variables (`var`) and immutable constants (`let`).

#### Constants (`let`)
Constants must be initialized when declared and cannot be reassigned:

```dorothy
let maxUsers: int = 100;
let greeting = "Hello";  // Type inferred as string

maxUsers = 200; // Compile Error: cannot assign to constant 'maxUsers'
```

The fields and the elements of a constant cannot be assigned either (`constant.assign`). For a fixed-size
array this includes `*xs = 1` and `*(xs + 1) = 1`.

#### Variables (`var`)
Variables can be reassigned:

```dorothy
var count: int = 0;
count = count + 1;
```

Only a variable, a field, an element or `*p` can be assigned. Anything else on the left of `=`, such as
`1 = n` or `xs.length = 3`, is a compile error (`assign.target`), and so is the address of a value that is
not stored, such as `&(n + 1)` (`address.target`).

A variable or constant can be used until the end of the block that declares it, which releases its value.
After that, its name is an error (`undefined.variable`), so declare it before the block to use it later:

```dorothy
if (found) { let name = "Dorothy"; }
printf("%s\n", name); // Compile Error: undefined variable 'name'
```

A block can declare a variable with the name of one outside, which it hides until it ends. The value
of the new one can still use the one outside, as in `{ let x = x + 1; }`. The code of an `if`, `else`, `while` or
`for` is a block also without braces.

#### Type Inference
Type annotations can be omitted when an initializer expression is provided:

```dorothy
let a = 42;             // inferred as long / int
let msg = "Dorothy";    // inferred as string
var pi = 3.14159;       // inferred as double
```

---

### Primitive Types

| Type | Size | LLVM IR | Description |
|------|------|---------|-------------|
| `char` | 1 byte | `i8` | 8-bit integer |
| `int` | 4 bytes | `i32` | 32-bit integer |
| `long` | 8 bytes | `i64` | 64-bit integer |
| `pointer` | Address-sized | `ptr` | Unowned raw address; defaults to `null` |
| `float` | 4 bytes | `float` | Single-precision floating point |
| `double` | 8 bytes | `double` | Double-precision floating point |
| `string` | Pointer | `ptr` | Dynamically allocated null-terminated string |
| `Array<T>` / `T[]` | Pointer | `ptr` | Dynamic heap-allocated array with element type `T` |

A `char` is signed (-128 to 127) in a variable, in a fixed-size array (`char[n]`) and
through a pointer. Indexing a `string` (`s[i]`) gives the byte as 0 to 255 instead.

`%` also works with `float` and `double`. The result has the sign of the left side,
as it does for integers: `-7.5 % 2` is `-1.5`.

Expressions compute with `long` and `double`. A number is converted to the declared
type when it is stored in a variable, field or array element, passed as an argument or
returned: a real number loses its fraction, and an integer that is too large for the type
keeps only its lower bits. The VM and native programs give the same results.

An integer that is known when the program is compiled, which is a literal or a calculation
with literals only, must fit in the type. Otherwise it is a compile error (`integer.range`):

```dorothy
let a: int = 5000000000;        // error: an int holds -2147483648 to 2147483647
let b: char = 200;              // error: a char holds -128 to 127
let c = 5000000000;             // a long, as every integer variable without a type
let d: int = c;                 // allowed: d is 705032704, the lower 32 bits
```

This holds for variables, assignments, arguments, return values, fields and array elements, but
not for the arguments of C functions. Comparisons are made with `long`, so `a == 5000000000` is allowed.

#### Raw pointers (`pointer`)

`pointer` is a built-in primitive type, distinct from `long` and class references.
It is nullable without a `?` suffix. `pointer.null` and `null` denote the same
null value: both can be assigned to a pointer and compare equal, and
`pointer.null` can also initialize a nullable class reference.

```dorothy
var ptr: pointer;               // defaults to null
var value: long = 41;
ptr = &value;
if (ptr != pointer.null) {
    *ptr = *ptr + 1;            // value becomes 42
}
ptr = null;                    // equivalent to ptr = pointer.null
```

Pointers can be passed to and returned from functions and methods, stored in
fields or `Array<pointer>`, and passed to imported C functions. Inferred
`var ptr = pointer.null;` also has type `pointer`. The LLVM backend uses native
`ptr` storage, parameters, and return values; the VM uses its own memory addresses.

`pointer<T>` also says what it points to. `*ptr` and `ptr[i]` read and write a value
of type `T`, and `i` counts values of that size. An inferred `var ptr = &value;`
takes `T` from `value`:

```dorothy
var small: int = 3;
var typed: pointer<int> = &small;
*typed = 9;                    // writes the 4 bytes of an int
var inferred = &small;         // pointer<int>
```

A plain `pointer` does not say what it points to, so `*ptr` and `ptr[i]` read and
write a `long` (8 bytes in the LLVM backend). Use it only for `long` values or as an
opaque handle: writing through a plain `pointer` to a smaller variable changes the
memory next to it. Dorothy does not check that an address fits the `T` of the pointer
it is stored in.

Adding an integer to a `pointer<T>`, or subtracting one, moves it by that many elements, as
in C, so `*(ptr + i)` is `ptr[i]`. The difference of two pointers to the same type is the
number of elements between them. The value of a fixed-size array is the address of its first
element, a `pointer<T>`:

```dorothy
var xs: int[3] = {4, 5, 6};
var first: pointer<int> = xs;  // the same as &xs[0]
var last = xs + 2;             // pointer<int>, to the 6
var count = last - first;      // 2
```

A plain `pointer` is counted in bytes instead, which suits opaque memory from C, such as the
fields of a C struct. The memory of the VM has no bytes, so the VM reports arithmetic on a plain
`pointer` as a compile error rather than giving another result. Other arithmetic, such as
`p * 2`, `p + 1.5` or the sum of two pointers, is a compile error (`pointer.arithmetic`).

Pointers can be compared with each other, with `null` and with integers, but not with a real number
(`operand.type`).

The value of a dynamic array, a `string` or an object is not an address for the program:
`*xs`, `*s` and `*obj` are compile errors (`pointer.dereference`), and so are arithmetic on
an array or an object (`operand.type`) and storing an array in a number (`array.type`).
Use `xs[i]`, `s[i]` or a field, or a pointer to the variable (`&xs`). For a fixed-size
array, `*xs` is the first element.

Writing a class, string, or array through a `pointer<T>` releases the old value, as
an assignment to the variable does, so memory from C must be zeroed first. A pointer
to a struct cannot be dereferenced; point to one of its fields.

A struct has no address, because its fields are stored apart from each other. `&p` and `&line.start`
are compile errors for a struct (`struct.type`); take the address of a field that is not a struct,
such as `&p.x` or `&line.start.x`.

An unchecked nullable pointer dereference is rejected by static null analysis, but a
pointer that is itself read through a pointer (`**ptr`) counts as checked.
Bounds, lifetime, and memory ownership are not tracked: pointers do not retain class
instances or automatically free foreign allocations. Arbitrary numbers are not implicitly pointers; use `&value`
or a C pointer-returning function to obtain an address.

See [example/pointer_demo.dorothy](example/pointer_demo.dorothy) for a sample that
runs in both the VM and LLVM targets.

#### Strings (`string`)
Dorothy supports native heap-allocated string operations:

- **String Literals**: `"Hello, World!"`
- **Concatenation (`+`)**: Chained string concatenation with dynamic memory allocation
- **Comparison (`==`, `!=`, `<`, `>`, `<=`, `>=`)**: Lexicographical comparison
- **Text from C**: a `pointer<char>`, a `char[n]` or the address that a C function returns can also be added to or
  compared with a string. `"" + buffer` copies the text to a string.

```dorothy
import "stdio.h";

func main() {
    let s1: string = "Hello, ";
    let s2: string = "World!";
    let full: string = s1 + s2; // "Hello, World!"

    if (full == "Hello, World!") {
        printf("%s\n", full);
    }
    return 0;
}
```

Anything else next to a string is a compile error (`operand.type`), such as `s + 65`, `s == n` or `s - 1`.
A byte `s[i]` is a number, so `t + s[i]` is an error too. Write a number or a character to a `char[n]` first:

```dorothy
var digits: char[32];
snprintf(digits, 32, "%d", n);
let text: string = "n = " + digits;
var one: char[2];
one[0] = s[i];
one[1] = 0;
let longer: string = text + one;
```

A string cannot be stored in an `int`, `char`, `float` or `double`, and is not a condition: write
`if (s != "")` or `if (s != null)`. A `long` variable counts as text only while it holds the result of a C function;
declare a parameter or a field for such an address as `pointer<char>`.

On the LLVM target, strings created at runtime (by `+`) are reference counted
and freed when nothing uses them any more:

- String variables, parameters, class fields, struct fields and the elements of an
  `Array<string>` own their value. Assigning a new value releases the old one, and the
  value is released when the variable goes out of scope, the object is destroyed, or
  the array is freed.
- A concatenation or a string returned from a function that is not stored anywhere
  is freed at the end of the statement, after it has been passed to any call in that
  statement. A C function must therefore not keep a string pointer it was given.
- String literals and `char*` values from C are never freed.
- A string stored in a `long` variable, field or parameter is kept alive for the rest of
  the program.

See [Memory management](#memory-management-arc-and-weak) for the rules shared by
strings, classes, structs and arrays.

A `string` is still a plain `char*`, so it can be passed to C functions directly.

#### Floating-Point & Mixed Arithmetic
Mixed integer and float arithmetic automatically widens to `double`:

```dorothy
func main() {
    let n: int = 3;
    let result: double = n + 1.5;   // 4.5
    return 0;
}
```

A function from a C header, such as `sqrt` after `import "math.h";`, takes and returns numbers of
the types in the header. An argument is converted to the type of the parameter, as in an
assignment: `sqrt(1764)` passes `1764.0`, and `abs(-42.5)` passes `-42`. A `float`, `double` or
`long double` result is a `double`, also in `var root = sqrt(2.0);`.

The compiler reads the headers with clang, also in `dorothy check`, and reports these errors:

- a function that no imported header declares (`undefined.function`), such as `toupper` without
  `import "ctype.h";`. A C macro is not a function. Nothing is reported if clang cannot read one of the headers.
- a wrong number of arguments (`argument.count`)
- a string, a dynamic array or an object for a number, and a real number for an address
  (`operand.type`, `array.type`)
- for a `char *`, an integer constant other than `0`, and an `int` or `char` value, such as `puts(65)` or
  `strcmp(s[0], "a")` (`operand.type`). A `long` is allowed, as it can hold an address from C. Other
  addresses, such as a `void *`, take any integer, because C uses numbers there too, such as an offset in
  OpenGL or `-1` for a handle that is not valid.

A program can define a function with the name of a C function, such as its own `abs` together with
`import "stdlib.h";`. The calls in the program then use that function, whatever the header declares.
The C library and Dorothy's own runtime keep using the C function. After `import name;`, which names one
C function, defining `name` is a compile error (`function.duplicate`).

An unsigned result of up to 32 bits is never negative: an `unsigned int` function that returns
`4294967295` gives that number, not `-1`. To compare an error value written as `-1` in C, store the
result in an `int` first, which keeps the 32 bits. An `unsigned long` result of 64 bits does not fit
in a `long`, so a value above `9223372036854775807` becomes negative.

Dividing an integer by 0 with `/` or `%` ends the program with an `ArithmeticException`
and exit code 1, on the VM and in a native build. A division of real numbers by 0 gives
an infinity or NaN.

---

### Null-Safety

Nullability is checked statically for managed class, string, and dynamic-array
references before either backend generates code. `T` requires a non-null value;
`T?` permits `null`. Use `null`, not numeric `0`, for nullable references.

A nullable receiver may be dereferenced only when control flow proves it non-null.
The checker follows assignments, both branches of `if`, early returns, and loop
back edges. It also checks reference arguments, constructor arguments, assignments,
return values, and array elements. A nullable result cannot be assigned or passed
to a non-null type without a proof that it is non-null.

```dorothy
class Player { }
impl Player {
    func score() -> int { return 42; }
}
func score(player: Player?) -> int {
    // player.score();              // Compile error: possibly null receiver
    if (player == null) {
        return 0;
    }
    return player.score();         // Non-null on this path
}
func main() -> int {
    var player: Player? = null;
    player = Player();
    return score(player);
}
```

Null checks use `== null` or `!= null`, with either operand order. Proofs are
limited to their lexical scope and control-flow path. Reassigning a local updates
its null state. Assignments and calls invalidate proofs about mutable fields,
including aliases. For a field that must remain usable across calls, capture a
local reference and check that local:

```dorothy
var player = container.player;
if (player != null) {
    container.clear();
    player.score();
}
```

Every non-null reference field must be initialized on every constructor exit
path, including reference fields nested inside value structs. Constructors
cannot expose a class's `this` or call instance methods, because fields may
still be uninitialized. The signature of an `impl` method must match its trait,
including which references are nullable.

Mutable arrays preserve element nullability: `Array<Player>` and `Array<Player?>`
cannot alias through an implicit conversion. Capture nullable elements in a local
and check that local before use. Empty array literals can be given an explicit
reference element type, such as `var players: Array<Player> = [];`.

The analysis is conservative: code it cannot prove safe is rejected. Runtime null
guards remain as defense in depth. Raw numeric addresses stored in `long`, pointer bounds/lifetimes,
and memory modified by imported C code are outside managed-reference analysis;
they retain the existing low-level interop semantics. Classes continue to require
the LLVM target.

---

### Classes, `impl` and Traits

A class holds data. Its methods are written in `impl` blocks, and types share behaviour through traits. Memory is managed by Automatic Reference Counting (ARC):

- **Classes & Constructors**: `class Name { var ...; constructor(...) { ... } }`
- **Methods**: `impl Name { func ... }`
- **Traits & Dynamic Dispatch**: `trait Speaks { func speak(); }`, `impl Speaks for Dog { ... }`, `any Speaks`
- **Reference Semantics**: Objects are passed by reference and automatically cleaned up when references reach zero.

```dorothy
import "stdio.h";

trait Animal {
    func speak();
}

class Dog {
    var name: string;
    constructor(name: string) {
        this.name = name;
    }
}

impl Animal for Dog {
    func speak() {
        printf("%s says: Woof!\n", this.name);
    }
}

func main() {
    let dog: any Animal = Dog("Pochi");
    dog.speak();
    return 0;
}
```

There is no inheritance: `class A: B`, `abstract`, `override`, `super`, and methods inside a `class` or `struct` body are errors. To share data, hold it in a field and call its methods.

A variable, field, parameter, result or array element of one class cannot hold an instance of another one
(`class.type`). To keep instances of several classes in one place, give it the type `any Trait`, and write
an `impl` of the trait for each class:

```dorothy
let pet: Dog = Cat();            // Compile Error: class Cat cannot be used as variable 'pet', which is class Dog
let pets: Array<any Animal> = [Dog("Pochi"), Cat()];
```

#### Behaviour with `impl` and `trait`

Methods are written outside the class or struct, in `impl` blocks. A `trait` lists methods that several types provide; a method with a body is a default that an `impl` may replace. Declarations can be in any order and in different files.

```dorothy
class Square {
    var side: int;
    constructor(side: int) { this.side = side; }
}

trait Shape {
    func area() -> int;
    func isLarge() -> int { return this.area() > 100; }
}

impl Square { func grow(amount: int) { this.side = this.side + amount; } }
impl Shape for Square { func area() -> int { return this.side * this.side; } }

func report(shape: any Shape) {                 // any class that implements Shape
    printf("%d\n", shape.area());
    let square: Square? = shape as Square;      // null when it is another class
    if (square != null) printf("side %d\n", square.side);
}
```

- `any Trait` holds a class instance and calls its implementation at run time. Structs can implement traits, but cannot be converted to `any`.
- `any` and `as` need the LLVM target. `impl` blocks for structs also run on the VM.

See [example/trait_demo.dorothy](example/trait_demo.dorothy) and the [specification](docs/spec/class-impl-trait.md) (in Japanese).

#### Memory management (ARC and `weak`)

On the LLVM target, class instances, runtime strings and arrays are reference
counted and freed as soon as nothing refers to them:

- **Owners**: variables, parameters, class fields, struct fields and array elements
  own the references they hold. Storing a new value retains it and releases the old
  one; a variable releases its value when it goes out of scope (also on `return`), and
  an object releases its fields when it is destroyed.
- **Structs** are values. Copying a struct (`var b: P = a;`, `b = a;`, passing it as an argument,
  returning it) gives the copy its own reference to every string, class and array it
  contains, and a struct variable releases them when it goes out of scope. A struct
  field of a class is released with the object.
- **Arrays** are shared by reference, like classes: `var b = a;` makes `a` and `b`
  refer to the same array. An array owns its string, class and array elements:
  `push`, `arr[i] = x` and array literals retain them; overwriting, `remove` and
  freeing the array release them (`Array<Array<T>>` is released recursively).
  A struct element owns the references in its fields in the same way.
- **Temporaries**: a concatenation, an array literal, or a string or array returned by
  a function is owned by the statement and freed at its end unless something stored
  it. A function returning a class, a string or an array hands the caller its own
  reference.

Reference counting cannot free objects that refer to each other (a reference
cycle). Break cycles with a `weak` field: a weak field does not keep its object
alive, and reads `null` once the object has been destroyed. It must have a nullable
class type.

```dorothy
class Tree {
    var root: Branch?;                 // the tree owns its branches
}
class Branch {
    weak var tree: Tree?;              // back reference: weak
}
```

Without `weak`, a `Tree` and its `Branch`es would keep each other alive
forever. The memory of a destroyed object stays allocated (but unusable) until its
last weak reference goes away, so that weak fields can detect its destruction.

`weak` is only allowed on class fields. Pointers (`pointer`) and values stored in
untracked slots (such as a class instance stored in a `long`) are not counted.

---

### Structures (`struct`)

Value-type structures with custom constructors:

```dorothy
struct Point {
    var x: int;
    var y: int;

    constructor(px: int, py: int) {
        this.x = px;
        this.y = py;
    }
}

func main() {
    let p: Point = Point(10, 20);
    return 0;
}
```

A struct without a constructor takes the values of its fields by name. The order
is free, and a field that is left out is `0` or `null`. Values without a name, unknown
fields and fields given twice are errors (`struct.field`), and so are values for a
struct whose `spec` has an `invariant`, which needs a constructor.

```dorothy
struct Size {
    var w: int;
    var h: int;
}

func main() -> int {
    let s: Size = Size(w=3, h=4);
    return s.w * s.h;
}
```


`p = q;` copies every field of `q` into `p`, and later changes of one do not affect
the other. Either side can be a variable, a struct in a field (`line.start = p;`) or
an array element. This assignment is a statement: it has no value, so `a = b = c;`
is an error for structs (`struct.type`).

#### Nested method receivers

Struct methods can be called through fields at any nesting depth, including
`outer.inner.method(...)` and `this.inner.method(...)`. The receiver aliases the
selected nested value, so mutations affect that instance while leaving sibling
fields and other outer values unchanged. Both VM and LLVM support nested value
struct receivers and recursive calls through those receivers.

```dorothy
struct Counter {
    var value: int;
}
impl Counter {
    func add(amount: int) -> int {
        this.value = this.value + amount;
        return this.value;
    }
}
struct Container {
    var counter: Counter;
}
impl Container {
    func add(amount: int) -> int { return this.counter.add(amount); }
}
func main() -> int {
    var box = Container();
    return box.counter.add(2) + box.add(3); // 2 + 5 = 7
}
```

LLVM also supports mixed paths through class and struct fields. Classes own
backing storage for their struct fields; nested struct methods mutate that
storage directly. Whole struct fields inside classes are assigned and copied
as values, like struct variables. Class-valued leaves
copied into local class references retain normal ARC ownership. As with other class features, paths containing class instances require LLVM.

Nullable receivers must be proved non-null before use. Missing fields or
methods, primitive receivers, and incorrect argument counts are compile errors.

---

### Fixed-Size Arrays (`T[n]`)

A local variable can be an array whose length is part of the declaration. Its elements
are in the stack frame and never move, so `&xs[i]` is allowed.

```dorothy
var xs: int[3] = {1, 2, 3};
var ys: int[8] = {1};           // the other 7 elements are 0
var zs: double[4];              // all elements are 0.0
var name: char[8] = "abc";      // the characters, and 0 at the end
```

More initial values than elements is a compile error (`array.initializer`); a string
counts the 0 at its end. The elements are numbers or plain `pointer`s, which are null without an
initial value. An array of `string` is a compile error (`array.reference`): the program would have
to count the references in the stack frame, also those written through a pointer to an element, and
`Array<string>` already does this. The length is at least 1. An index is an integer
(`array.index`), and the array as a whole cannot be assigned (`array.assign`).

An index that is out of range, also in `&xs[i]`, ends the program with an
`IndexOutOfBoundsException` and exit code 1, on the VM and in a native build, also with
optimization. A pointer to an element does not know the length, so `p[i]` and `*(xs + i)` are
not checked.

---

### Dynamic Arrays & Generics (`Array<T>` / `T[]`)

Dorothy supports dynamically sized arrays with generic type parameters (`Array<T>`) or shorthand array type syntax (`T[]`):

- **Type Annotations**: `int[]`, `string[]`, `Array<int>`, `Array<string>`, `Array<Player>`
- **Array Literals**: `[]`, `[1, 2, 3]`, `["Alice", "Bob"]`
- **Inferred Types**: `var xs = [["a"], ["b"]];` is an `Array<Array<string>>`, so `var ys = xs[0];` is an
  `Array<string>`. Integers and real numbers together give `Array<double>`. Other elements of different types,
  such as instances of two classes, are a compile error (`array.element`), and so is using an array as one of
  other numbers, such as an `int[]` as a `long[]` or a `double[]` (`array.type`).
- **Inferred Integers**: without a declared type, `[1, 2]` is an `int[]` if every element fits in an `int`, and a
  `long[]` otherwise. Calculations with literals only, such as `60 * 60`, count by their value, and comparisons
  fit. Other elements count by their type: an `int` or `char` variable, field, element or function result fits,
  but a `long`, any other calculation (`i + 1` is made with 64 bits), a C function result and a variable such as
  `let n = 3;`, which is a `long`, do not. `[]` is a `long[]`. All of this also holds inside nested arrays, so
  `[[1], [x]]` is a `long[][]` if `x` is a `long`.
  Where a type is expected, as in `let xs: long[] = [1, 2];` or a call `f([1, 2])`, the literal has that type.
  Write the type when larger numbers are added later: as in any `int[]`, adding the literal `5000000000` is a
  compile error (`integer.range`), and a calculated number that does not fit in an `int` loses its upper bits.
- **Dynamic Resizing**: Arrays automatically expand on heap memory as elements are added.
- **Methods and Properties**:
  - `arr.push(elem)`: Appends an element to the end of the array.
  - `arr.remove(elem)`: Removes the first matching element (value equality for primitive types, the same text for `string`, instance reference equality for objects). Returns `1` if an element was removed, `0` otherwise. `null` only matches `null`, not `""`. In an array of objects or arrays, an argument that `==` cannot compare with an element is a compile error (`operand.type`), such as a position: `players.remove(0)`.
  - `arr[index]`: Reads or writes (`arr[index] = val`) the element at `index` (0-indexed). Bounds checking is enforced at runtime, raising an `IndexOutOfBoundsException` if violated.
  - `&arr[index]` is a compile error (`array.address`) for every element type and index. `push` can move
    the elements, which would leave the pointer dangling, and each element is kept in an 8-byte slot whose
    contents differ from a variable of type `T` (an `int` or `float`, for example). Copy the element to a
    variable and write it back, or use a fixed-size array (`var xs: int[3];`), whose elements never move.
    The address of a field of an element (`&arr[index].x`) is allowed.
  - `arr.length` / `arr.size()`: Returns the current number of elements in the array (`long`).
  - Any other method, or a wrong number of arguments, is a compile error (`array.method`).
  - **Structs**: an array stores its own copy of each struct. `var p: P = arr[i];`, `f(arr[i])`,
    `return arr[i];`, `arr[j] = arr[i]` and `arr.push(arr[i])` copy the element, so changing the copy
    does not change the array. `arr[i].x = 1;` and `arr[i].method()` work on the element itself, as
    they do for a struct in a field. `p = arr[i];` replaces an existing variable with a copy.
    `arr.remove` does not accept structs; `dorothy check` reports this as `struct.element`.
- **Comparison**: `==` and `!=` tell whether both sides are the same array, not whether the elements are
  equal. The same holds for instances of a class. Both can also be compared with `null`, a plain
  `pointer` and an address that a C function returned, and an instance with a `long`, which can hold its
  address. Any other comparison is a compile error (`operand.type`): `a < b`, `a == 1`, or two arrays or
  classes of different types. Compare `a.length`, an element or a field instead.
- **Memory**: On the LLVM target an array is freed together with the strings, objects
  and arrays it holds when its last reference goes away (see
  [Memory management](#memory-management-arc-and-weak)).

```dorothy
import "stdio.h";

class Player {
    var name: string;
    constructor(n: string) {
        this.name = n;
    }
}

func main() -> int {
    // Array creation with literal
    var numbers: int[] = [10, 20, 30];
    numbers.push(40);

    // Modify element by index
    numbers[0] = 100;

    // Loop through elements
    var i: int = 0;
    for (i = 0; i < numbers.length; i = i + 1) {
        printf("%d\n", numbers[i]);
    }

    // Generic object array
    var p1: Player = Player("Alice");
    var p2: Player = Player("Bob");
    var team: Array<Player> = [p1, p2];

    team.remove(p1); // Removes by reference equality
    printf("Remaining players: %ld\n", team.length);

    return 0;
}
```

---

### Design Specifications (`spec`)

A `.spec.dorothy` file states what a type or function may use and change. The compiler rejects code that does not follow it, and lists what is not implemented yet.

```dorothy
// account.spec.dorothy
stereotype DomainLogic { uses only DomainLogic; }   // a reusable set of rules

spec class Account as DomainLogic {
    var balance: int;                               // the class must have it; it can have more
    exposes only withdraw;                          // nothing else can be called from outside
    func withdraw(amount: int) -> int { writes this.balance; }
}
```

- `spec class T` and `spec struct T` describe a type. Write the properties that other code may refer to: the type must have each of them, with the same type. Its other properties are up to the implementation, and only the type itself can refer to them.
- `uses only` limits the types and functions that are used directly.
- `writes` lists the fields that may be changed. Once a type has a `spec`, other code needs a declaration to write to its fields.
- To give several names to one of these, write them in a block, one on each line: `exposes only {` … `}`. Commas are not allowed.
- A `stereotype` names a role. Besides the three rules above, it can say that it is only `for class` or `for struct`, which properties and methods each type must have (`var id: int;`, `func count() -> int;`), that the types have no visible properties (`var none;`), and who may use them (`used only by ApplicationService;`).
- `spec trait T`, `spec impl T for C` and `spec func f(...)` describe traits, implementations and functions.

Contracts are proved at compile time:

```dorothy
spec class Account {
    var balance: int;
    invariant this.balance >= 0;
    func withdraw(amount: int) -> int {
        requires amount > 0;                                            // the caller's duty
        ensures result == 0 || this.balance == old(this.balance) - amount;  // the implementation's duty
    }
}
```

```text
bank.dorothy:9:12: error[contract.requires]: 'amount > 0' of Account.withdraw does not hold when amount = 0
```

A clause that depends on something the compiler cannot know, such as the result of a C function, gives a `contract.unproved` warning and is checked when the program runs. `--no-contracts` leaves those checks out.

Proving can take most of the time of a build. While you work on a large program, `--no-verify` builds or runs it without proving anything: every clause is checked when the program runs, even one that never holds, and the indices, divisions, loops and overflows described below are not reported. Errors in types, null safety and the other rules of a `spec` are still found. `dorothy check` always proves, so run it before you share the code.

`forall` and `exists` say something about every number of a range, or about one of them. The end of the range is not part of it. They can be used in `requires` and `ensures`:

```dorothy
spec func largest(a: long[]) -> long {
    requires a.length > 0;
    ensures forall i in 0..a.length : a[i] <= result;
    ensures exists i in 0..a.length : a[i] == result;
}
```

With an empty range, `forall` holds and `exists` does not. The compiler uses a `forall` in a `requires` wherever the code reads such an element. It also finds out what a loop has done to the elements before `i`, if the contract says the same about all of them: for a loop that fills or searches an array, or for the first clause above. What it cannot prove, such as the second clause or the result of a sort, is checked when the program runs, by a loop over the range.

To accept only contracts that are proved, use Strict Contracts mode: `dorothy check --strict <file>`, or `{"verify": {"strict": true}}` in `.dorothy/settings.json`, which applies to builds too. Then `contract.unproved`, `flow.unproved`, `overflow.range` and `overflow.unproved` are errors, so the exit code is not 0. Files that follow other settings, such as those of a library, keep the warnings, which say why they are not errors.

`dorothy check` ends with the share of the clauses that is proved. What may only fail because a number is too large counts apart, and the last part shows how much has no contract at all:

```text
contracts: 8 proved, 1 unproved, 0 may overflow, 0 violated (88% proved); 6 of 13 functions without a contract
```

`--stats` shows the same for each type and function. With `--json`, both are in a last line with the code `contract.summary`.

When the built-in prover cannot decide a condition, Dorothy asks the SMT solver [Z3](https://github.com/Z3Prover/z3), if there is a `z3` (version 4.8.12 to 5.x) in `PATH`. It is optional, and not part of Dorothy. Set the environment variable `DOROTHY_Z3` to the path of another one, or to `off`. The line after `contracts:` tells whether it was used. See [the use of Z3](docs/spec/z3.md) (in Japanese).

The compiler also checks that the index of an array is in range and that an integer is not divided by zero, in code with or without a contract:

```text
main.dorothy:3:12: warning[array.bounds]: 'a[i]' in get is out of bounds when i = -1, a.length = 0
```

`array.bounds` and `division.zero` come with values for which it goes wrong. `array.unproved` and `division.unproved` mean that the compiler cannot tell. An `if` or a `requires` that rules the values out is enough to end the warning. To make them errors, or turn them off, set `verify.rules` in `.dorothy/settings.json`, such as `{"verify": {"rules": {"array.bounds": "error"}}}`.

An `ensures` only says what holds when a function returns, so the compiler also looks for a value that becomes less with every iteration or recursive call. `termination.unproved` means that a function with an `ensures` is not known to return, and `termination.never` that a loop or a recursion never ends. A loop that is endless on purpose, such as `while (1 == 1)`, gives no warning in a function without an `ensures`.

A number that is too large for its type wraps around, so `n + 1` is not always larger than `n`. When a contract is only true because no calculation wraps around, `overflow.range` shows a value for which one does, and `overflow.unproved` means that the compiler cannot tell. The contract is then checked when the program runs. A limit such as `requires n < 2147483647;` ends the warning and the check.

`A ==> B` means `!A || B`. Use it to write a decision table. The compiler checks the table before there is an implementation: it warns about an input that no case covers (`contract.incomplete`) and rejects cases that ask for different results for the same input (`contract.conflict`), in both cases with the values of such an input. What it cannot decide is a `contract.undecided` warning.

```dorothy
spec func discount(total: int, member: int) -> int {
    requires total >= 0;
    ensures member != 0 && total >= 10000 ==> result == 20;
    ensures member != 0 && total <  10000 ==> result == 10;
    ensures member == 0                   ==> result == 0;
}
```

Every class, struct and function except `main` needs a `spec`, in builds and in `dorothy check`; without one, the compiler reports `spec.required`. Traits and C functions do not need one. A `spec` may be empty, so read what it says when you review it.

To require a stereotype too, put this in `.dorothy/settings.json` at the root of the project. Each source file follows the nearest settings in the directories above it, so imported libraries outside the project are not affected. See [the settings](docs/spec/settings.md) (in Japanese).

```json
{ "architecture": { "requireStereotype": { "class": true, "struct": false } } }
```

An `example "name" { ... expect condition; }` block is a test. `dorothy check <file> [--json] [--strict] [--stats]` reports every problem and runs each example in its own process.

`dorothy graph <file> [--focus <name>]` prints a [Mermaid](https://mermaid.js.org/) flowchart of the specs, which GitHub draws in a `mermaid` code block. A solid arrow is what `uses only` allows, a dotted arrow is the fields that `writes` allows, and a dashed border marks a type or function without `uses only`. `--focus` keeps one type or function and its direct neighbors; repeat it for more.

`spec flow` describes a business process without naming a class: its states and the transitions between them. A property can have the flow as its type, and the compiler compares the contracts of all types with the flow, even before they are implemented.

```dorothy
// order.spec.dorothy
spec flow OrderFlow {
    initial Ordered;
    Ordered -> Paid;
    terminal Paid;
}

spec class Order {
    var status: OrderFlow;
    constructor() { ensures this.status == Ordered; }
    func pay() { requires this.status == Ordered; ensures this.status == Paid; }
}
```

It reports states that cannot be reached or cannot end (`flow.unreachable`, `flow.dead_end`), a contract that allows a transition outside the flow (`flow.transition`), and a transition that no operation takes (`flow.missing`). When a contract does not say enough, it gives a `flow.unproved` warning instead. Code outside contracts writes a state as `OrderFlow.Paid`. `dorothy graph <file> --flow OrderFlow` prints the flow as a Mermaid state diagram. See [example/spec_demo/order.spec.dorothy](example/spec_demo/order.spec.dorothy) and the [specification](docs/spec/spec-flow.md) (in Japanese).

`spec relation` describes data that spans several types: how many objects belong together, and which properties are unique.

```dorothy
// shop.spec.dorothy
spec relation ShopData {
    Customer 1 -> 0..* Order;   // an order has one customer, who can have any number of orders
    Order 1 -> 1..* OrderItem;
    invariant unique Customer.email in Shop.customers;
}

spec class Order {
    var customer: Customer;
    var items: OrderItem[];
    invariant this.items.length >= 1;
}
```

The compiler finds the properties that hold the references and compares their types, invariants and contracts with the relations, even before they are implemented. It reports a design that breaks a relation (`relation.null`, `relation.count`, `relation.unique`), a relation that no property stands for (`relation.missing`), and, as a `relation.unproved` warning, what the specs do not prove. When several properties fit, write `by Order.customer` after the relation. `dorothy graph <file> --relation ShopData` prints a Mermaid ER diagram. See [example/spec_demo/shop.spec.dorothy](example/spec_demo/shop.spec.dorothy) and the [specification](docs/spec/spec-relation.md) (in Japanese).

See [example/spec_demo](example/spec_demo/account.dorothy) and the [specification](docs/spec/spec-block.md) (in Japanese).

### Style Rules (`dorothy lint`)

`dorothy lint <file>` reports code that is correct but breaks a rule on how to write it, in the file and in the `.spec.dorothy` files it imports. `dorothy check` does not include these rules.

```text
shop.dorothy:4:9: warning[lint.naming]: variable 'unit_price' is not in lowerCamelCase
shop.dorothy:9:9: warning[lint.prefer_let]: 'total' is never reassigned; declare it with 'let'
0 errors, 2 warnings
```

With `--json`, it prints one JSON object per line, in the same form as `dorothy check --json`. The exit code is 1 when there is an error, and 0 when there are only warnings.

| Rule | Reports |
| :--- | :--- |
| `naming` | Types not in `UpperCamelCase`; functions, variables, parameters and properties not in `lowerCamelCase` |
| `unused_variable`, `unused_parameter`, `unused_import` | What nothing uses |
| `unreachable` | Code after a `return` |
| `empty_block` | An empty block without a comment |
| `prefer_let` | A `var` that is never reassigned |
| `max_function_lines` (60), `max_parameters` (6), `max_depth` (4) | Functions over the limit |

Every rule is a warning by default. Change that, or a limit, in `.dorothy/settings.json` at the root of the project:

```json
{
  "lint": {
    "rules": {
      "naming": "error",
      "prefer_let": "off",
      "max_parameters": { "severity": "warning", "max": 8 }
    }
  }
}
```

To allow something in one place, write a comment on that line or above it: `// lint:ignore naming: the C library calls this name`. `// lint:ignore-file naming` is for the whole file.

See the [specification](docs/spec/lint.md) (in Japanese).

### Control Flow

`&&`, `||` and `!` take numbers and give 0 or 1. The right side only runs when it is needed, so `p != null && p.hp > 0` is safe.

```dorothy
if (a > 0) {
    return a;
} else {
    return 0;
}

while (i < 10) {
    i = i + 1;
}

for (i = 0; i < 10; i = i + 1) {
    arr[i] = i;
}
```

---

## Glinda Framework

Glinda is an Entity-Component System (ECS) framework for Dorothy that enables building 2D games and interactive graphical applications using SDL2.

A component is a class that implements the `Component` trait. Only `getName` is
required; `init`, `update` and `render` do nothing by default. Each of them is
given the entity the component belongs to:

```dorothy
class Gravity {
    var strength: int;
    constructor(strength: int) { this.strength = strength; }
}

impl Component for Gravity {
    func getName() -> string { return "Gravity"; }
    func update(owner: Entity) {
        let t: TransformComponent? = owner.getComponent("Transform") as TransformComponent;
        if (t != null) { t.vy = t.vy + this.strength; }
    }
}
```

`getComponent` returns `any Component?`; `as` turns it into the class, or `null`
if it is another one. Modules that a game can extend take an object implementing
a trait: `GlindaApp.setCloseHandler()`, `GlindaAudio.setAmbient()`,
`MunchkinScriptChecker.setHooks()`, `MunchkinScreen.setHooks()` and `MunchkinScreens.setMaker()`.

Every class and function has a `spec` in the `.spec.dorothy` file next to its
module. Change settings with the methods it exposes, such as `setStepDt()`; code
that writes to a field of these classes itself needs a `spec` with `writes`. Only
the properties written in their specs can be used from outside.

SDL window and renderer handles use `pointer`, and components draw in
`render(owner: Entity, ren: pointer)`. Check handles against `pointer.null`; Glinda
explicitly destroys SDL resources and resets the handles during cleanup.
Keyboard examples obtain `SDL_GetKeyboardState(pointer.null)` as a `pointer`
and use `glinda_key_down(state, scancode)` to read individual bytes. Indexing a plain
`pointer` reads `long`-sized values and should not be used for SDL's byte array.

### Ending an App

`GlindaApp.run` returns when the user presses Esc or closes the window, or when the
app calls `stop()`. Both of the user's ways out can be changed:

- `app.setQuitOnEscape(0)` leaves Esc to the app, for example to close a menu.
  Read it like any other key, with `glinda_key_down(state, 41)`.
- `app.setCloseHandler(handler)` asks `handler` each time the user tries to close
  the window. `allowsClose` returns 1 to end `run`, or 0 to keep it going. It is
  not asked about Esc or `stop()`.

```dorothy
class ConfirmClose {
    var asked: int;
    constructor() { this.asked = 0; }
}

// The first try only shows a question; the second one closes the window.
impl GlindaCloseHandler for ConfirmClose {
    func allowsClose(app: GlindaApp) -> int {
        if (this.asked == 1) { return 1; }
        this.asked = 1;
        return 0;
    }
}

app.setQuitOnEscape(0);
app.setCloseHandler(ConfirmClose());
```

### Modules

`frameworks/glinda/glinda.dorothy` holds the ECS core. The other modules are
separate files; import only the ones you use. Each file starts with a short
usage example.

| File | Provides |
| :--- | :--- |
| `glinda/math.dorothy` | `GlindaMath` (sin, atan2, exp, sqrt, clamp, ...) and `GlindaRandom`, a repeatable generator |
| `glinda/model.dorothy` | `GlindaModel`: triangles and colours from a Wavefront OBJ file and its MTL files. Loading again replaces the model |
| `glinda/region.dorothy` | `GlindaRegionMap`: named places drawn in a modelling tool, with "is this point inside" and "which is nearest" |
| `glinda/raster.dorothy` | `GlindaRaster`: software 3D with a depth buffer, a spotlight and haze |
| `glinda/gpu.dorothy` | `GlindaGpu`: 3D on the GPU with OpenGL. See [3D on the GPU](#3d-on-the-gpu) |
| `glinda/light.dorothy` | `GlindaGpuLight`: the spotlight and haze of `GlindaRaster` on the GPU. See [Light](#light) |
| `glinda/audio.dorothy` | `GlindaAudio`: WAV files and synthesized sounds, mixed in stereo |
| `glinda/text.dorothy` | `GlindaText`: text drawing (needs SDL2_ttf) |
| `munchkin/munchkin.dorothy` | The Munchkin scripting runtime: scenarios as coroutines, commands defined in `.mck` |
| `munchkin/check.dorothy` | `MunchkinScriptChecker`: finds mistakes in a `.mck` file before it runs |
| `munchkin/screen.dorothy` | `MunchkinScreen` and `MunchkinTextBridgeComponent`: `ui` blocks drawn with text (needs SDL2_ttf) |

A program that imports a module needing SDL2_ttf must also link it. `dorothy`
does so itself; otherwise add `$(pkg-config --cflags --libs sdl2 SDL2_ttf)`. The Munchkin language is described
in [frameworks/munchkin/docs/SPEC.md](frameworks/munchkin/docs/SPEC.md).

### 3D on the GPU

`GlindaGpu` draws a `GlindaModel` with OpenGL 1.1. Cameras and lenses mean the same
as in `GlindaRaster`, so both show the same picture, but `GlindaGpu` is faster and can
move, turn and scale a model each time it draws it:

```dorothy
let gpu: GlindaGpu = GlindaGpu(800, 500);
if (gpu.open("Title") == 0) { return 1; }   // prints why OpenGL cannot be used
// Every frame:
gpu.setCamera(x, y, z, yaw, pitch);
gpu.begin();
gpu.drawMesh(room);                         // where the file puts it
gpu.drawMeshAt(robot, x, y, z, yaw, scale); // as often as you like
gpu.present();
// At the end:
gpu.close();
```

- `setCulling(1)` skips faces seen from behind. It is faster for closed models, but
  walls made of a single face disappear from one side, so it is off at first.
- The shading of a model is fixed when it is loaded, and turns with it.
- `load()` may replace a model at any time. Call `gpu.release(model)` when a model is
  no longer needed; `close()` releases all of them.
- The spotlight and haze of `GlindaRaster` are in a module of their own: see [Light](#light).
  Images are shown only here.
- When the program also imports `glinda.dorothy`, import `GL/gl.h` or `gpu.dorothy` before it.

#### Images on Models

Materials with an image (`map_Kd`) show it where the faces have texture coordinates
(`vt`, written `v/vt` or `v/vt/vn`). `load()` reads the names; `GlindaGpu` reads the images
when it first draws the model, or earlier with `loadImages`:

```dorothy
if (model.load("models/", "house.obj") == 0) { return 1; }
if (gpu.open("Title") == 0) { return 1; }
if (gpu.loadImages(model) == 0) { return 1; }   // prints the names it cannot read
```

- Images are BMP files, which SDL2 reads without another library. Convert PNG and JPEG files
  first, for example with `magick brick.png brick.bmp`, and change the name in the MTL file.
- A file name is relative to the folder of the MTL file and may contain spaces.
- The image is multiplied with the colour (`Kd`), the shading and the glow (`Ke`) of the
  material. Write `Kd 1 1 1` to show it as it is; without a `Kd` line it is a little darker.
  It never gets brighter than in the file.
- Images repeat outside 0 to 1. Faces without `vt`, materials without an image and images that
  cannot be read show the plain colour. One model may mix all of them.
- Not supported: options of `map_Kd` (`-s`, `-o` and so on; they are taken as part of the file
  name, so `loadImages` fails), transparent images (alpha is ignored) and other maps such as
  `map_Bump`.
- `GlindaRaster` ignores images and shows the plain colour, as before.

#### Light

`GlindaGpuLight` lights the models with a shader: a spotlight, ambient light, glowing materials,
haze and light scattered by the air. The settings have the names and meanings of `GlindaRaster`,
and the picture is the same:

```dorothy
import "frameworks/glinda/light.dorothy";   // also imports gpu.dorothy

let light: GlindaGpuLight = GlindaGpuLight(gpu);
light.open();                               // after gpu.open()
light.setLamp(6.0, 2.2, 1.0, 0.9, 0.7);     // reach, strength, red, green, blue
light.setAmbient(0.15, 1.4);                // light everywhere, strength of Ke
light.setSpotlight(400.0, 250.0, 200.0, 200.0, 0.0);
// Every frame:
gpu.begin();
light.begin();                              // takes over the settings
gpu.drawMesh(room);
gpu.present();
```

- `open()` needs OpenGL 2.0. Without it, or if OpenGL refuses the shader, it prints why and returns
  0. The program may go on: the models then have their plain colours, as without the light.
- The light stays on, also in the next frames, until `light.end()`. 2D and text are not lit.
- The spotlight is an ellipse in the picture of `gpu.width` x `gpu.height`, as in `GlindaRaster`.
  Its first radius is 0, which is off.
- After `gpu.close()` and another `gpu.open()`, call `light.open()` again.
- `setShaders(vertex, fragment)` takes shaders of your own, in GLSL 1.10.
- On Windows it needs a `dorothy` that is newer than 0.0.8.

#### 2D and Text over 3D

`gpu.overlay()` returns an `SDL_Renderer` for the same window. Shapes, `GlindaText` and
components draw over the 3D picture with it, without any change:

```dorothy
let ren: pointer = gpu.overlay();           // after open(); null if SDL cannot do it
// Every frame:
gpu.begin();
gpu.drawMesh(room);
glinda_draw_rect(ren, 20, 20, 200, 16, 220, 60, 60, 255);
text.draw(ren, 20, 40, "Health", "body", 18, 255, 255, 255, 0);
gpu.present();
```

A `GlindaApp` can run in this window too. Call `useWindow` instead of `initSDL`, and draw
the 3D picture in the `render` of a component that comes first in the scene:

```dorothy
if (app.useWindow(gpu.window, gpu.overlay()) != 0) { return 1; }
app.setScene(scene);
app.run();      // shows each frame itself: no gpu.present()
gpu.close();    // the app leaves the window open
```

- What is drawn later covers what was drawn before, in 3D and in 2D. `begin()` empties the
  whole window, so call it before any 2D.
- `close()` also frees the textures made with the renderer, so load your own again after you
  open the window again. A `GlindaText` can be kept: it works with every `SDL_Renderer`, also
  with several at once.

The design and a comparison of speed are in [docs/glinda-gpu.md](docs/glinda-gpu.md) (in Japanese).

### Prerequisites & Installation

To run Glinda applications, install SDL2 and pkg-config:

```sh
# macOS (Homebrew)
brew install sdl2 pkg-config

# Ubuntu / Debian
sudo apt-get install -y libsdl2-dev pkg-config

# Fedora / RHEL
sudo dnf install -y SDL2-devel pkgconf-pkg-config
```

### Running Examples

To compile and run the provided Breakout game example:

```sh
# 1. Emit LLVM IR and compile with Clang linking SDL2
dorothy --emit-llvm example/breakout.dorothy | clang -x ir - -o breakout $(pkg-config --cflags --libs sdl2)

# 2. Run the executable
./breakout
```

Or run the ECS feature demo:

```sh
dorothy --emit-llvm example/glinda_demo.dorothy | clang -x ir - -o glinda_demo $(pkg-config --cflags --libs sdl2)
./glinda_demo
```

Or walk through a room drawn on the GPU (on macOS, write `-framework OpenGL` for `-lGL`; on Windows, `-lopengl32`):

```sh
dorothy --emit-llvm example/glinda_3d_demo.dorothy | clang -x ir - -o glinda_3d_demo $(pkg-config --cflags --libs sdl2) -lGL
./glinda_3d_demo
```

Or take a flashlight to a dark room:

```sh
dorothy --emit-llvm example/glinda_3d_light_demo.dorothy | clang -x ir - -o glinda_3d_light_demo $(pkg-config --cflags --libs sdl2) -lGL
./glinda_3d_light_demo
```

Or see a health bar and a line of text over a 3D room. It needs SDL2_ttf and the path of a font:

```sh
dorothy --emit-llvm example/glinda_3d_overlay_demo.dorothy | clang -x ir - -o glinda_3d_overlay_demo $(pkg-config --cflags --libs sdl2 SDL2_ttf) -lGL
./glinda_3d_overlay_demo /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf
```

---

## Editor Support (VS Code)

Dorothy provides syntax highlighting and language support for Visual Studio Code.

### Installation

To install the extension locally:

```sh
make vscode
```

Or manually link the extension:

```sh
mkdir -p ~/.vscode/extensions
ln -sfn "$(pwd)/editors/vscode" ~/.vscode/extensions/dorothy-vscode
```

After installation, reload VS Code (`Cmd+Shift+P` -> `Developer: Reload Window`).

---

## Project Structure

```
dorothy/
├── cli/        # CLI entry point (main.cpp)
├── editors/    # Editor support extensions (VS Code syntax highlighting)
├── frameworks/ # High-level frameworks (e.g., Glinda ECS framework)
├── include/    # Headers (lexer, parser, AST, codegen, typechecker)
├── src/        # Implementation (lexer, parser, AST, VM, LLVM codegen, typechecker)
├── example/    # Example programs (Breakout, Glinda demo, etc.)
├── tests/      # Tests of the language (tests/language/) and of the parts of the compiler (Google Test)
├── Lib/        # Built static library
├── obj/        # Object files
└── dist/       # Built binary
```

## Authors

- **tomoya** — [tombee-studio](https://github.com/tombee-studio/)

## License

[MIT License](LICENSE.md)

The binaries of a release also contain parts of the runtime libraries of their compilers. Their notices are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), which is attached to each release.


### Recursive struct methods

Structs get instance methods from `impl` blocks. Calls use runtime call frames,
so direct and mutual recursion preserve each invocation's parameters and locals.
The same is true of constructors, which can make other structs of their own type.
The receiver is passed by reference: updates through `this` affect the original
struct, while separate struct instances remain independent.

```dorothy
struct Factorial {
    var calls: int;
    constructor() { this.calls = 0; }
}
impl Factorial {
    func value(n: int) -> int {
        this.calls = this.calls + 1;
        if (n <= 1) { return 1; }
        return n * this.value(n - 1);
    }
}
func main() -> int {
    var calculator = Factorial();
    return calculator.value(5); // 120; calculator.calls == 5
}
```

Primitive struct methods work in both the VM and LLVM targets; managed class,
string, and array features retain their existing target limitations. Struct
method parameters can be primitive or reference types; struct values as parameters
or return values of struct methods are currently rejected explicitly. Methods and
constructors of a class take struct values, and its methods return them, as
functions do: `let q: P = k.move(p);` passes and returns a copy. To use the fields
or methods of a returned struct, store it in a variable first. Floating results
use the VM's existing single-precision representation and a canonical `double`
ABI in LLVM. The VM rejects implicit integer/floating representation changes at
struct method argument and return boundaries; use floating expressions for a
floating declaration. LLVM supports its normal numeric coercions at these
boundaries. Method signatures are known before generation, so mutually recursive
methods may refer to a later method of the same struct. Class methods also
support recursion on the LLVM target, including calls through `any`. Structs
themselves retain value semantics.
