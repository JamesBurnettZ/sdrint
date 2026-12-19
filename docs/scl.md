# SCL, the sdrint codec language

sdrint does not contain the AMBE+2 voice decoder (DMR, NXDN, dPMR, Yaesu
System Fusion, P25 Phase 2), because AMBE+2 may be covered by patents. Its
source, `ambe2.scl` in the separate **[cmbe](https://github.com/JamesBurnettZ/cmbe)** repository, is written in SCL, a small
language of sdrint's own. When the user asks for it (*Settings → Voice
codecs*), sdrint downloads that file, or takes a copy the user has, compiles
it on their computer and keeps it as source. It is compiled again each time
sdrint starts. The compiler and the machine that runs the result are in
[`engine/scl`](../engine/scl) and work the same on Linux, Windows and macOS.

An SCL program can only compute: it has no input or output, no pointers and
no heap. Every array index is checked, and each call is limited in how much
work it may do and how deeply it may nest, so a broken or hostile source gives
wrong sound at worst.

## The language

C, with less of it.

- **Types:** `int` (64-bit), `float` (64-bit), arrays of them with sizes
  fixed in the source (`int fr[4][24]`), and `struct`s of those.
- **Constants:** `const float PI = 3.14159;` and tables:
  `const int T[2][3] = {{1, 2, 3}, {4, 5, 6}};` (the braces may also be flat).
  Constants cannot be changed or passed to functions. There are no other
  global variables, so one program can run on several threads at once.
- **Functions:** `int name(int x, float y, int a[49], parms p) { ... }`.
  Single values are passed as copies, arrays and structs by reference, with
  exactly the sizes of the parameter. A function must come before its first
  use; it may call itself. Returns `int`, `float` or `void`.
- **Statements:** declarations (`int i, a[8], n = 3;`), `=`, `+=` `-=` `*=`
  `/=` `%=` `&=` `|=` `^=` `<<=` `>>=`, `++` and `--`, calls, `if`/`else`,
  `while`, `for (init; test; step)`, `break`, `continue`, `return`.
  Assignments are statements, not expressions. Local variables start at 0.
- **Expressions:** as in C: `|| && | ^ & == != < <= > >= << >> + - * / % ! ~`
  and unary `-`. Whole numbers become floats where needed; a float becomes a
  whole number only with `int(x)` (towards zero). `float(x)` converts too.
- **Functions built in:** `cos sin tan acos asin atan atan2 sqrt exp log log2
  log10 pow fabs floor ceil fmod`, and `abs`.
- `module NAME "VERSION";` at the start names the program.
- Comments as in C: `//` and `/* */`.

## What an AMBE+2 decoder must provide

See [`engine/scl/ambe2.h`](../engine/scl/ambe2.h): `struct parms` laid out
as mbelib's `mbe_parms`, and `ecc_c0`, `ecc_data`, `demodulate` and
`decode_parms`. sdrint checks all of them before using a source. Every build
that can run what it builds, and finds a copy of cmbe beside sdrint
(or at `-DSDRINT_CODECS_DIR=`), compiles its `ambe2.scl` with `scl-check`.
The address sdrint downloads it from is set with `-DSDRINT_CODEC_URL=`.
