# P4 shader demand ranking

Generated data: `docs/shader_demand.json`  
Tool: `tools/shaders/demand_rank.py`  
Test: `tests/shader_demand_test.py`

## Method

1. Resolve `Skyrim - Shaders.bsa` and `Skyrim - Cooked shadersfx.bsa` from
   `D:\Skyrim\Data`, falling back to the harness copy for the retail archive.
   Missing required inputs are named `DEMAND_INPUT_MISSING` failures.
2. Load the committed coverage, docs plans, five world-pack manifests/plans,
   generated TEV table, and generated PICA VS tables. Reuse
   `tools/shaders/runtime_audit.py` to distinguish executable `D9PicaVsProgram`
   rows from draw-disabled `D9PicaVsPlan` rows.
3. Read each BSA directory, then parse one FXP package at a time with
   `tools/skyrim/shaders.py` and SHA-256 each bytecode chunk. No payload is
   extracted to disk. Package name/index/stage come from the actual archived
   path and chunk tag; no `V0`/`P0` filename is invented.
4. Scan a size snapshot of every `*.log` below `C:\SkyrimN3DS_build`, read-only.
   A log join requires a `V0`/`P0` hash token or an exact SHA-256 on a line that
   also contains `shadersfx`. The log path and 1-based line number are retained.
5. `rank` is the P4 translation work order: **no plan**, then plan-only, then
   draw-enabled; within a status, log hits, distinct shipped package paths,
   base-census chunk count, pack and SHA-256 break ties. `evidence_rank` keeps
   the same evidence ordering without the status-first work-queue policy.

The P4 definition of **no plan** is the world-pack/docs catalog definition from
`WORLD_SHADER_CLOSURE.md`. `docs/shader_coverage.json` additionally counts the
broader scheduler catalog; those scheduler-only contracts are not promoted to
pack plans here.

## Measured counts

| Measurement | `Skyrim - Shaders.bsa` | `Skyrim - Cooked shadersfx.bsa` |
|---|---:|---:|
| Packages | 122 | 123 |
| Chunks | 10,475 | 12,201 |
| Distinct SHA-256 hashes | 6,659 | 6,671 |
| World-census hashes matched | 6,546 | 6,486 |
| World-census hashes absent | 0 | 60 |
| Hashes outside the world census | 113 | 185 |

| World P4 measurement | Count |
|---|---:|
| Census hashes / chunks | 6,546 / 10,161 |
| Pack/docs plans | 691 |
| Draw-enabled / plan-only / no plan | 18 / 673 / 5,855 |
| Hashes with archive evidence | 6,546 |
| Hashes with no archive evidence | 0 |
| Hashes with runtime-open log evidence | 0 |
| Hashes with no runtime-open log evidence | 6,546 |
| Unplanned hashes with no runtime-open log evidence | 5,855 |

The final log snapshot scanned **4,450 files / 1,365,377,784 bytes** and found
**0 `shadersfx` lines**. The active log tree can grow between runs; each run
records its own snapshot counts.

Coverage reconciliation: the global committed census is 6,659 hashes / 10,475
chunks. The five world packs contain 6,546 hashes. Coverage counts 6,524 planned
world hashes because it includes 5,833 scheduler-only contracts; subtracting
that overlay leaves 691 pack/docs plans and 5,855 P4-unplanned hashes. The
remaining 22 coverage refusals are the varying-budget rows.

Full ranker wall time: **13.547 s**. Tests: system pytest **4 passed in 0.25 s**;
direct venv unittest **4 tests, OK in 0.181 s**. The venv has no `pytest` module,
so no package was installed.

## Top 20 P4 translation work rank

All 20 are `no plan`. `refs` is the number of distinct archived package paths
containing the hash; `chunks` is its base-census occurrence count. Every row is
**shipped-only evidence**: no runtime-open log line was found.

| # | SHA-256 prefix | Pack | Actual package / index / stage | refs | chunks | Status |
|---:|---|---|---|---:|---:|---|
| 1 | `06aa117c677959b6` | skinning | `shaders001` / 001 / ps | 2 | 16 | no plan |
| 2 | `14db34d71a4bc63f` | skinning | `shaders001` / 001 / ps | 2 | 16 | no plan |
| 3 | `53fe44bbf0df4169` | lighting | `p203001` / 059 / ps | 2 | 10 | no plan |
| 4 | `6b95db62925cd2db` | lighting | `p23001` / 059 / ps | 2 | 10 | no plan |
| 5 | `997083d1e3f0e092` | lighting | `p20801` / 059 / ps | 2 | 10 | no plan |
| 6 | `a47654d2b4aa4571` | lighting | `p1801` / 059 / ps | 2 | 10 | no plan |
| 7 | `c157fddc80953f6d` | lighting | `p200001` / 059 / ps | 2 | 10 | no plan |
| 8 | `c2b26bfeb2b3a875` | lighting | `p10801` / 059 / ps | 2 | 10 | no plan |
| 9 | `d8a0ed61a53d04be` | lighting | `p1` / 059 / ps | 2 | 10 | no plan |
| 10 | `f43b6dc2e1479082` | lighting | `p23001` / 059 / ps | 2 | 10 | no plan |
| 11 | `954fb18dd8c81c7c` | skinning | `pc00001` / 059 / ps | 2 | 10 | no plan |
| 12 | `cfbba75c4130fea2` | lighting | `shaders001` / 001 / ps | 2 | 9 | no plan |
| 13 | `032687db8217f4ca` | lighting | `p1` / 059 / ps | 2 | 8 | no plan |
| 14 | `32e4418ba35e6486` | lighting | `p200001` / 059 / ps | 2 | 8 | no plan |
| 15 | `5e5c1dfefb3d3bbd` | lighting | `p10801` / 059 / ps | 2 | 8 | no plan |
| 16 | `5fb795186c472f7a` | lighting | `p203001` / 059 / ps | 2 | 8 | no plan |
| 17 | `6682cb26c1f07dcb` | lighting | `p23001` / 059 / ps | 2 | 8 | no plan |
| 18 | `b13f4d18d59c6458` | lighting | `p20801` / 059 / ps | 2 | 8 | no plan |
| 19 | `bda33984324b6334` | lighting | `shaders001` / 001 / ps | 2 | 8 | no plan |
| 20 | `c3e5eedb1eacb2fb` | lighting | `p200001` / 059 / ps | 2 | 8 | no plan |

## Facts vs inferences

**Facts**

- The package/chunk/hash counts and per-hash archive joins above were measured
  from the two BSAs. Every base-census world hash occurs in the retail archive
  exactly its committed number of times.
- The 691/18/673/5,855 plan/status split is a join of committed manifests,
  plans and generated runtime tables. It is not a frame or device result.
- No `shadersfx` open line exists in the scanned log snapshot. Therefore no row
  has observed runtime-open evidence.
- Cooked lacks 60 hashes present in the base world census. No archive override
  or load-order assumption is made from that observation.

**Inferences / limits**

- Distinct package references and census chunk occurrences are static shipped
  prevalence proxies. They are **not** observed scene frequency.
- The status-first work rank is a translation policy, not a measured demand
  score. With zero log hits, the top 20 are the highest-prevalence unplanned
  candidates, not proof that the engine reached them.
- Archive membership does not prove a package was opened, a shader was bound,
  a draw occurred, or output was correct. `draw-enabled` means a committed
  artifact exists; it does not mean the shader works.
- A future log hit raises a row by recorded open-line count, but an open line
  remains reached-path evidence rather than draw/pixel proof.

No required ranker input was missing or refused. `D:\Skyrim\Data` supplied both
BSAs; the harness fallback was not used.
