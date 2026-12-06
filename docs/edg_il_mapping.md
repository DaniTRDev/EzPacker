# EDG C/C++ IL → EzMir Node-by-Node Mapping

With `DO_IL_LOWERING=1`, `IA64_ABI=1`, and `LOWER_C99_IL=1`, EDG lowers C++ (classes, virtual tables, RTTI, exceptions, templates, lambdas, constructors/destructors, name mangling) and C99/GNU extensions (VLAs, complex numbers, compound literals) into **lowered C-level IL** (`il_def.h`).

## 1. Storage Classes (`a_storage_class`)
| EDG Enum | Meaning | EzMir Mapping |
|---|---|---|
| `sc_unspecified` | External definition (function or global) | `MirLinkage::External` |
| `sc_extern` | External declaration | `MirLinkage::External` (declaration) |
| `sc_static` | Internal linkage (file-scope or local static) | `MirLinkage::Internal` |
| `sc_auto` / `sc_register` | Local stack variable or parameter | `ALLOCA` in entry block (or param reg) |
| `sc_typedef` / `sc_asm` | Typedef / asm function | Skipped / asm stub |

## 2. Types (`a_type_kind`)
| EDG Enum | Meaning | EzMir Mapping |
|---|---|---|
| `tk_void` | `void` | `typeTable->voidType()` |
| `tk_integer` (`tk_enum`) | Signed/unsigned integers, `bool`, `char`, `enum`, `__int128` | `i1` / `i8` / `i16` / `i32` / `i64` / `i128` by `ty->size` |
| `tk_float` | `float`, `double`, `long double` | `f32` (`fk_float`) / `f64` (`fk_double`, `fk_long_double`) |
| `tk_pointer` | Pointer or C++ reference (lowered to pointer) | `typeTable->getPtr(pointee)` |
| `tk_array` | Fixed-size array | `typeTable->getArray(elem, num_elements)` |
| `tk_struct` / `tk_union` / `tk_class` | Struct, union, or lowered C++ class | `MirStructType` / `MirUnionType` using EDG `ty->size`, `ty->alignment`, `field->offset` |
| `tk_routine` | Function signature | `MirFunctionType` (return type, param types, `has_ellipsis`) |
| `tk_typeref` | Typedef / `const` / `volatile` / `restrict` | Unwrapped via `skip_typerefs(ty)` |

## 3. Constants (`a_constant_repr_kind`)
| EDG Enum | Meaning | EzMir Mapping |
|---|---|---|
| `ck_integer` | Integer, char, enum, `nullptr_t`, int-cast-to-ptr | `MirInteger` (`FlexInt`) |
| `ck_float` | Floating-point constant | `MirFloat` (`double`) |
| `ck_string` | String literal | Internal `MirGlobalVar` (`.rodata`) + `MirReference` |
| `ck_address` | Address of variable, routine, label, string | `MirReference` (global/function/block) + optional offset |
| `ck_aggregate` | Constant struct/array initializer list | Recursive byte/field initializer in `MirGlobalVar` |
| `ck_init_repeat` | Repeated element in array initializer | Repeated element emission |
| `ck_dynamic_init` | Runtime-initialized subobject | Handled by `stmk_init` / lowered init |
| `ck_void` | `void` constant | No-op / `nullptr` |

## 4. Statements (`a_statement_kind`)
| EDG Enum | Meaning | EzMir Mapping |
|---|---|---|
| `stmk_expr` | Expression statement | Lower expression, discard result |
| `stmk_block` | Compound block `{ ... }` | Lower child statements sequentially |
| `stmk_if` | `if (cond) then else` | `BR_COND` → `then_bb` / `else_bb` → `merge_bb` |
| `stmk_while` | `while (cond) body` | `cond_bb` → `BR_COND` → `body_bb` → `JMP cond_bb` |
| `stmk_end_test_while` | `do body while (cond)` | `body_bb` → `BR_COND` → `body_bb` / `exit_bb` |
| `stmk_for` | `for (init; cond; incr) body` | `init` → `cond_bb` → `body_bb` → `incr_bb` → `JMP cond_bb` |
| `stmk_switch` | `switch (expr) body` | Sorted balanced BST (or single/linear) over `switch_case` list |
| `stmk_switch_case` | `case N:` / `default:` | Target block for `stmk_switch` |
| `stmk_goto` | `goto label` | `JMP` to label's `MirBlock` |
| `stmk_label` | `label:` | `MirBlock` |
| `stmk_return` | `return [expr]` | `RET [val]` |
| `stmk_init` | Dynamic local variable initialization | Lower `dynamic_init` into `STORE` / `CALL` |
| `stmk_decl` | Local declaration | No-op (allocas hoisted to entry block) |
| `stmk_empty` | `;` | No-op |
| `stmk_stmt_expr_result` | GNU `({ ...; expr; })` result | Lower `expr` and yield its value |

## 5. Expressions (`an_expr_node_kind` & `an_expr_operator_kind`)
| EDG Enum | Meaning | EzMir Mapping |
|---|---|---|
| `enk_constant` | Literal / constant | `MirInteger` / `MirFloat` / `MirReference` |
| `enk_variable` | Local, param, or global variable | `ALLOCA` ptr (local) or `MirReference` (global) + `LOAD` if rvalue |
| `enk_field` | Struct/union member | `GET_ELEMENT_PTR` / `ADD` byte offset (`field->offset`) |
| `enk_operation` | Unary / binary / ternary / call / cast | Dispatched by `an_expr_operator_kind`: |
| `  eok_assign` | `=` (scalar or struct copy) | `STORE` (scalar) or `MEMCPY` (aggregate) |
| `  eok_add` / `eok_subtract` / `eok_multiply` / `eok_divide` / `eok_remainder` | `+`, `-`, `*`, `/`, `%` (int/float/ptr) | `ADD`/`SUB`/`MUL`/`IMUL`/`DIV`/`IDIV`/`SREM`/`UREM`/`FADD`/`FSUB`/`FMUL`/`FDIV` |
| `  eok_bit_and` / `eok_bit_or` / `eok_bit_xor` / `eok_shift_left` / `eok_shift_right` | `&`, `\|`, `^`, `<<`, `>>` | `AND`/`OR`/`XOR`/`SHL`/`SHR`/`SAR` |
| `  eok_negate` / `eok_complement` / `eok_not` | `-x`, `~x`, `!x` | `SUB 0, x` / `FNEG`, `XOR -1`, `CMP_EQ x, 0` |
| `  eok_eq` / `eok_ne` / `eok_lt` / `eok_gt` / `eok_le` / `eok_ge` | Comparisons (int/uint/float/ptr) | `CMP_*` / `FCMP_*` |
| `  eok_land` / `eok_lor` | `&&`, `\|\|` (short-circuit) | Control-flow diamond + `PHI`/stack slot |
| `  eok_question` | `cond ? a : b` | Control-flow diamond + `PHI`/stack slot |
| `  eok_comma` | `a, b` | Lower `a`, return `b` |
| `  eok_cast` / `eok_ref_cast` | Explicit/implicit conversions | `TRUNC`/`SEXT`/`ZEXT`/`SITOFP`/`UITOFP`/`FPTOSI`/`FPTOUI`/`FPEXT`/`FPTRUNC`/`BITCAST` |
| `  eok_address_of` / `eok_indirect` | `&x`, `*p` | Lvalue address / `LOAD` |
| `  eok_subscript` | `a[i]` | `ADD` (`base + i * elem_size`) |
| `  eok_dot_field` / `eok_points_to_field` | `s.f`, `p->f` | `base + field->offset` (+ bitfield mask/shift) |
| `  eok_call` | Function call (direct or indirect) | `CALL` |
| `  eok_pre_incr` / `eok_post_incr` / `eok_pre_decr` / `eok_post_decr` | `++x`, `x++`, `--x`, `x--` | Load, add/sub 1 (or ptr stride), store, return old/new |
| `  eok_padd` / `eok_psubtract` / `eok_pdiff` | Pointer arithmetic & difference | `ADD`/`SUB` scaled by pointee size; `SUB` + `IDIV` |
| `  eok_compound_assign` (`+=`, `-=`, etc.) | Compound assignment | Load LHS, apply op, store LHS |
| `enk_statement` | GNU `({ ... })` | Lower block statements, return `stmk_stmt_expr_result` |
| `enk_temp_init` | C99 compound literal / lowered temp | Allocate temp `ALLOCA`, run init, return temp |
| `enk_reuse_value` | Shared subexpression | Evaluate once, cache result |
