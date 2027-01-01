# Definition files and documentation files

A **definition file** (`.d.luau`) tells the language server about globals and types that your environment provides, such as
the API of a custom engine. A **documentation file** (`.json`) adds the text shown for them in hover, autocomplete and
signature help.

Definition file syntax is unstable and may change with new Luau releases.

## Example

`mylib.d.luau`:

```luau
export type Point = {
    x: number,
    y: number,
}

declare extern type Timer with
    --- Seconds since the last reset.
    Elapsed: number
    --- Restarts the timer.
    function Reset(self): ()
end

declare mathx: {
    add: (a: Point, b: Point) -> Point,
}

--- Creates a new timer.
declare function newTimer(name: string): Timer
```

`mylib.d.json`:

```json
{
    "@mylib/global/mathx": { "documentation": "Point helpers." },
    "@mylib/global/mathx.add": { "documentation": "Adds two points." },
    "@mylib/global/mathx.add/param/0": { "documentation": "Left operand." },
    "@mylib/global/mathx.add/param/1": { "documentation": "Right operand." },
    "@mylib/globaltype/Point": { "documentation": "A 2D point." },
    "@mylib/globaltype/Point.x": { "documentation": "Horizontal position." }
}
```

A script can then use these names:

```luau
local sum: Point = mathx.add({ x = 1, y = 2 }, { x = 3, y = 4 })
local timer = newTimer("round")
timer:Reset()
```

## Loading the files

### VS Code

```json
{
    "luau-lsp.platform.type": "standard",
    "luau-lsp.types.definitionFiles": {
        "mylib": "mylib.d.luau"
    },
    "luau-lsp.types.documentationFiles": ["mylib.d.json"]
}
```

- The key (`mylib`) is the package name used in the documentation file, with an `@` in front.
- Relative paths are resolved against the first workspace folder. `~/` and `http(s)://` URLs are also accepted.
- Omit `luau-lsp.platform.type` if you want to keep the Roblox types as well.
- Reload the language server after changing these files.

### Other editors

Pass the files on the command line:

```sh
luau-lsp lsp --definitions:@mylib=mylib.d.luau --docs=mylib.d.json
```

Both options can be repeated. The server does not load definition files from the `luau-lsp.types.definitionFiles` setting:
use `--definitions`. Still set it if your editor can send it, so that the server does not report diagnostics on the
definition file itself when you open it.

### `luau-lsp analyze`

```sh
luau-lsp analyze --platform=standard --definitions:@mylib=mylib.d.luau --ignore="*.d.luau" .
```

`analyze` also reads `luau-lsp.types.definitionFiles` from a file passed with `--settings`. It has no `--docs` option.
When you analyze a directory, ignore your definition files as above: otherwise they are checked as ordinary scripts,
where `declare` is a syntax error.

## Definition file reference

A definition file accepts type declarations and the following:

| Syntax                                                  | Declares                        |
| ------------------------------------------------------- | ------------------------------- |
| `declare name: Type`                                    | A global variable or library    |
| `declare function name<T>(arg: T, ...: any): T`         | A global function               |
| `declare extern type Name extends Parent with ... end`  | A nominal type (`extends` is optional) |
| `export type Name = ...`                                | A type that scripts can use     |

- Every parameter of a `declare function`, including `...`, must have a type.
- Methods in an extern type are written `function name(self, ...)`, with `self` first and without a type.
- An extern type can also contain properties (`name: Type`, optionally prefixed by `read` or `write`), string keys
  (`["some key"]: Type`) and one indexer (`[KeyType]: ValueType`).
- A `type` without `export` is private to the definition file. Extern types are always visible to scripts.

Text for hover and autocomplete can also be written as [Moonwave](https://github.com/evaera/moonwave) comments (`---` or
`--[=[ ]=]`) directly above a declaration or member. An entry in a documentation file takes priority over the comment.

The first line may hold metadata used by the Roblox platform, written by the
[Roblox type generator](../scripts/dumpRobloxTypes.py): `--#METADATA#{"CREATABLE_INSTANCES": [], "SERVICES": []}`.
You do not need it for other environments.

## Documentation file reference

The file is a JSON object. Each key is a **documentation symbol**, and `@mylib` below is the package name:

| Symbol                               | Documents                                                  |
| ------------------------------------ | ---------------------------------------------------------- |
| `@mylib/global/name`                 | A `declare`d global or function                            |
| `@mylib/global/name.member`          | A member of a global table                                 |
| `@mylib/globaltype/Name`             | An exported type or extern type                            |
| `@mylib/globaltype/Name.member`      | A member of that type                                      |
| `<function symbol>/param/0`          | A parameter, counted from 0. In a method, `self` is 0      |

Each entry can have these fields, all optional:

```json
{
    "@mylib/global/newTimer": {
        "documentation": "Creates a new timer.",
        "learn_more_link": "https://example.com/timer",
        "code_sample": "local timer = newTimer(\"round\")"
    }
}
```

For an overloaded function (`declare f: ((string) -> ()) & ((number) -> ())`), the entry for the function can list
`"overloads"`: an object mapping each signature, as Luau prints it, to the symbol of another entry, by convention
`<symbol>/overload/<signature>`. See the
[Roblox API documentation file](https://luau-lsp.pages.dev/api-docs/en-us.json) for real examples.

## Common problems

- **Nothing from the definition file is defined.** A single syntax or type error rejects the whole file. The errors are
  reported as diagnostics on the definition file.
- **`declare class` does not parse.** Use `declare extern type Name with ... end`.
- **Parameter text does not appear.** It is read from the `.../param/N` entries, not from a `params` field.
- **Part of the documentation file is ignored.** An entry with `returns` but no `params` stops loading at that entry.
  Neither field is needed, so remove them.
- **Documentation for a deeply nested member does not appear.** Symbols are only created one level deep:
  `@mylib/global/lib.member`, not `lib.inner.member`.
- **A global typed with an exported type has no member documentation.** For `declare lib: LibType`, where `LibType` is
  exported by the same file, use `@mylib/globaltype/LibType.member`.
- **One definition file cannot see the types of another.** Apart from `@roblox`, which is loaded first, do not rely on
  the load order. Keep related declarations in one file.
- **Only one of two files is loaded.** Each definition file needs its own package name.
