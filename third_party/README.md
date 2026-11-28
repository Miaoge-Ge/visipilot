# third_party — offline vendored dependencies

All content here is downloaded and extracted verbatim from pinned upstream
releases by `tools/env/fetch_deps.py` (Python `urllib` only — `curl`/`git`
HTTPS is broken on this machine). The authoritative record of versions, URLs,
SHA-256 and sizes is [`tools/env/DEPS.lock.json`](../tools/env/DEPS.lock.json);
the human-readable report is [`tools/env/REPORT.md`](../tools/env/REPORT.md).

| directory | version | license | notes |
|---|---|---|---|
| `catch2/` | v3.16.1 (latest stable v3) | BSL-1.0 (`LICENSE.txt`) | full source tree, consumed via `add_subdirectory`; `Catch2::Catch2WithMain` |
| `cli11/` | v2.4.2 | BSD-3-Clause (`LICENSE`) | single header `cli11.hpp` from the GitHub release asset |
| `spdlog/` | v1.15.3 | MIT (`LICENSE`) | full source tree; header-only by default, `add_subdirectory` also available |
| `json/` | v3.11.3 | MIT (`LICENSE.MIT`) | single header `json.hpp` from the GitHub release asset |

## Local compatibility shims (not upstream content)

To let application code use the canonical include spellings while keeping the
single headers where the task requires them, two forwarding headers exist:

| file | forwards to | canonical include |
|---|---|---|
| `cli11/CLI/CLI.hpp` | `../cli11.hpp` | `#include <CLI/CLI.hpp>` |
| `json/nlohmann/json.hpp` | `../json.hpp` | `#include <nlohmann/json.hpp>` |

Both are one-line `#pragma once` + `#include` wrappers; add
`third_party/cli11` and `third_party/json` to the include path and both
spellings work. Delete them if the project standardises on
`#include "cli11.hpp"` / `#include "json.hpp"`.

## Refreshing / verifying

```powershell
python tools/env/fetch_deps.py                # idempotent: verifies cache + keeps trees
python tools/env/fetch_deps.py --verify-only  # offline hash/marker check
python tools/env/fetch_deps.py --force        # re-download everything
```

Upstream trees are kept intact (docs/tests/examples included for Catch2 and
spdlog), which is why the total is ~11.1 MiB / 769 files rather than a few
hundred KiB. That keeps license headers, CMake packaging and upstream file
structure exactly as released; pruning is a packaging-time decision, not a
vendoring one.
