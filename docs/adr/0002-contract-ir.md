# ADR 0002: contract IR and language 2 types

Date: 2026-12-29\
Status: accepted

## Context

External pricing code could only see textual conditions from `requirements`. It
needs types, units, observation identities and structure without depending on
the private parser structures.

## Decision

- New syntax needs `language 2`, so no accepted version 1 file changes meaning.
- `xscript::ir::contract_ir` is a plain value copied from a bound or residual
  contract. It holds only what unpaid obligations reach. Editing it does not
  change the contract.
- Node operands always have smaller indices. `validate` checks that, and checks
  types with the same rules the parser uses.
- An observable is identified by kind, identifier, currencies, tenor and
  category. Its key is the `fixing_key` name, so `advance` and `evaluate` keep
  their signatures.
- The library holds no reference data. Identifiers are canonical as bound, and
  the application resolves aliases before `bind`. Calendars arrive with
  schedules.
- The fingerprint is 64-bit FNV-1a of the canonical dump. It is for caching and
  comparison. It is not tamper-proof, and persistence should store the dump.

## Consequences

The dump is stable across layout and `let` names. It is not a normal form:
reordering declarations or renaming a parameter can change it. Bound terms are
part of it, so two bookings differ. Code generation will need a separate key
that leaves dynamic values out.

Raising `kSchemaVersion` is required when a field, operation or rule changes.
