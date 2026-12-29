# Reference tables

What the audits in `tools/` compare our Lua functions with: the names the original engine, FAF's engine and
the shipped scripts use. Names, the Lua state a function belongs to, and counts. No text and no code of the game is here.

| File | What | Where it comes from |
|---|---|---|
| `retail_bindings.txt` | names and classes of the original engine's functions | the game's program |
| `luadoc_1.5.3599.tsv` | in which Lua state each of them exists | the `LUADOC` command of the game's console |
| `faf_engine_api.tsv` | names, parameters and return types of FAF's engine | the annotations in FAForever/fa |
| `lua_surface.tsv`, `boundary-shapes.tsv` | which names the shipped scripts call and define, and where | a scan of the installed game |
| `live-surface.tsv`, `binding-contracts*.tsv` | what our engine offers, and what is expected of it | our own runs and notes |
| `deleted-bindings.tsv` | functions that we had and the game does not need, with the reason | our own notes |

The help texts and addresses of the first two and the descriptions of the third are left out, because they are not ours;
those columns have a dash. Some audits want the full tables. You can make those of the first and the third from your own
copies:

```bash
python3 tools/pe_anchor.py --write-reference                    # needs capstone, pefile and OSC_FA_PATH
python3 tools/parse_faf_engine_api.py --from <clone of FAForever/fa>
```

They go into `refs/local/`, which git ignores, and the tools read them there. Never add them to the repository.

## Following one function through the tables

A function that we offer to the game's scripts is looked at in this order. The first two steps are made by the program, the
others by `tools/`, and each has a test that fails when the table is no longer true.

| Question | Table | Made by | Test |
|---|---|---|---|
| Do we offer it, without any game? | `tools/offered_bindings.tsv` | `opensupcom --dump-bindings` | `binding_mirror_surface_check` |
| Is it there after a real start, and is it still ours or a script's? | `tools/live_bindings.tsv` | `tools/state_placement_audit.py --regenerate` | `state_placement_gate` |
| Whose is it? | `refs/live-surface.tsv` | `tools/live_surface_contract.py --update` | `live_surface_gate` |
| Has the original it, on that class, and does a script call it? | `tools/binding_ledger.tsv` | `tools/binding_ledger.py` | `binding_ledger_check` |
| Does it do what it should, on a real object? | `refs/binding-contracts*.tsv` | by hand, and `tools/generate_contracts.py` | `contract_boots` |
| We had it and took it out: why? | `refs/deleted-bindings.tsv`, `tools/invented_triage.tsv` | by hand | `invented_triage_status_check` |

For example `GetOrderBitmapNames`: `refs/lua_surface.tsv` says that `lua/ui/game/orders.lua` calls and defines it. No list of an
original has it. `refs/deleted-bindings.tsv` says why ours went, and in the first two tables it is missing.

`tools/live_bindings.tsv` names the build that wrote it, whose commit need not be in this repository. The second command above
writes the file again with yours.
