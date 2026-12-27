# Expression grammar and binding rules

GrafeqReborn accepts two spellings of the same mathematics.  *Compatibility*
binding (the default) matches the notation used by the classic `.gqs` example
corpus that ships with the project; *standard* binding follows ordinary
textbook precedence.  This note records the parts that surprise people.

"Binding" means which operation consumes which neighbouring term when there
are no spaces, brackets or explicit operators.

## The trig-call power rule (toggleable)

In compatibility mode a power written immediately after a trigonometric
function **call** belongs to the argument, not to the call:

| Input | Compatibility | Standard |
|---|---|---|
| `sin(x-9)^2` | `sin((x-9)^2)` | `(sin(x-9))^2` |
| `cos(x)^2` | `cos(x^2)` | `(cos(x))^2` |
| `sin[x]^2` | `sin(x^2)` | `(sin(x))^2` |
| `sin^2(x-9)` | `(sin(x-9))^2` | `(sin(x-9))^2` |
| `sin x^2` | `sin(x^2)` | `sin(x^2)` |

The rule applies to circular, hyperbolic, inverse, square (`q`) and diamond
(`d`) trig functions.  It does **not** apply to `floor`, `if`, `sqrt`, `abs`
and friends: `floor(x)^2` is `(floor(x))^2` in both modes.  The distinction
matters because the compatibility reading draws a chirped wave (`y <
1/4*sin((x-9)^2) + 1/2`) where the standard reading draws a constant-
frequency one.  It is implemented in the parser's `makeFunctionResult`.

### Choosing the mode

- **Compatibility** (default, and always used when importing `.gqs`): the
  middle column.
- **Standard**: View > Function Binding, or `"bindingNormal": true` in a
  `.gqjson` file, or `GQ_BINDING_MODE=normal` for `gqcli` and the tests.
- C API: `gq_set_binding_mode(1)` selects standard, `0` selects
  compatibility; `gq_get_binding_mode()` reports the current mode.  Toggling
  in the GUI revalidates and re-renders every relation immediately.

The switch is deliberately narrow.  It changes only the rule above, because
that is the only rule that alters the meaning of a complete expression that
looks like an ordinary function call.  Concatenated names (`sinxsiny`),
unparenthesised arguments (`sin2x`) and `+/-` stay accepted in both modes so
that imported formula text never becomes invalid.

## Fixed compatibility rules (both modes)

1. **Postfix factorial binds tighter than exponentiation.**  `2^3!` is
   `2^(3!) = 64` and `3!^2` is `(3!)^2 = 36`.
2. **An unparenthesised argument consumes a multiplicative term.**
   `sin2x = sin(2x)`, `sin x y = sin(x*y)`, `sin2/3sqrt(x) =
   sin((2/3)*sqrt(x))`.
3. **A trig function after a value starts a new outer factor.**
   `sin x cos x = (sin x)(cos x)`, not `sin(x*cos(x))`.  This is the apparent
   contradiction the notation has always carried: multiplication is tighter
   than the function in `sin2x`, looser in `sin x cos x`.
4. **Adjacent functions nest.**  `sinsin(x) = sin(sin(x))`,
   `sinsin(siny-cosx)x = sin(sin(siny-cosx)*x)`.
5. **Names, variables and constants concatenate without spaces.**
   `xcosy = x*cos(y)`, `sinxsiny = sin(x)*sin(y)`, `piArctany = pi*atan(y)`.
   The lexer takes the longest known function name, otherwise one letter.
6. **Brackets close an argument.**  `sin(x)y = sin(x)*y`; only an
   unparenthesised call consumes the following multiplicative term.
   Brackets and parentheses are interchangeable.
7. **Absolute-value bars are special.**  `|x|` is absolute value and
   consecutive bars nest (`||x|/4|`).  A bar after a value opens a factor
   except at the top level of an enclosing absolute-value expression.
8. **Degrees, minutes and seconds are multiplicative suffixes.**  `°` is
   `*pi/180`, `'` is `*pi/10800`, `''` is `*pi/648000`, so `5'33''` is the
   product `(5*pi/10800) * (33*pi/648000)` rather than an angle sum.
9. **`+/-` is a branch operator.**  Up to six occurrences expand into all
   sign combinations joined by logical OR; above six the parser keeps a
   safety fallback.
10. **Comparisons chain.**  `0 < x < y < 1` means `0 < x and x < y and y < 1`.
11. **`and`, `or`, `not` are reserved logical words**, never implicit
    products.  A relation line may contain several `\t`-separated
    constraints (their conjunction) and relation-local parameter definitions
    (`X=...`).
12. **`mod(a,b)` is the non-negative remainder** computed with `|b|`, so
    `mod(5,-3)=2`.

## Explicit parametric curves

A relation that is exactly a conjunction of two explicit equations with one
free parameter is drawn as a planar parametric curve:

```
x = sin(3t) && y = sin(4t)
```

The parameter is the single unbound name (`t` by convention); each equation
must have `x` or `y` alone on one side and only that parameter on the other.
The renderer derives a common period from the expressions and sweeps that
period once, so the whole closed curve is covered without guessing points.
This is an existential projection over the parameter, not a three-dimensional
slice.  Extra inequalities or other constraints do not qualify; a parameter
expression for which no common period can be derived (for example `x = t &&
y = t^2`) keeps the ordinary two-variable semantics and remains conservatively
uncertain rather than being drawn with an invented parameter range.

## Exactness notes

- Structurally identical operands short-circuit comparisons, so `x^2 = x^2`
  and `sin(x) <= sin(x)` are proven true instead of being decided by two
  independent interval evaluations.
- Non-negative integer gamma values use `arb_fac_ui`, so `3!`, `2^3!` and
  `3!^2` are exact and draw their curves.
- A point-sign test treats a tiny ball that contains zero as a root, so
  `y = ln(e)` still draws when the height falls on a pixel boundary.

## Verification

`tools/check_binding.py` covers both modes, the trig-call power rule,
`sin^2x`, unparenthesised arguments, factorial precedence and the
structural-equality shortcut.  The other regression gates are the
`tools/check_*.py` scripts described in the README's Tests section and
registered with CTest (syntax, multi-valued inverses, inverse domains,
rational gcd/lcm, soundness, polar view and `.gqs` round-trip).
