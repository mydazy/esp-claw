# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this project is

ESP-Claw is Espressif's "Chat Coding" agent framework for IoT devices on ESP32-series chips. It runs a local Agent Loop (LLM tool-use orchestration + structured memory + skill activation + dynamic Lua) directly on-device, with IM channels (QQ / Telegram / WeChat / Feishu) and MCP as both client and server. The codebase ships ONE reference application — `application/basic_demo` — that wires everything together for several supported boards.

Upstream parent docs apply (see `~/GitHub/.claude/CLAUDE.md` for the workspace ESP32-S3 internal-RAM rules, FreeRTOS priority table, I2C/PSRAM constraints, etc.). This file only documents what's specific to this repo.

## Build, flash, format

ESP-IDF v5.5.4 is the recommended toolchain (this repo, unlike P30-V2/E20 which pin to 5.4/5.5, follows `5.5.4`). The application sits in `application/basic_demo/`; all `idf.py` commands run from there.

```bash
cd application/basic_demo

# 1. Generate per-board files (esp-bmgr-assist required, install once: pip install esp-bmgr-assist)
idf.py gen-bmgr-config -c ./boards -b esp32_S3_DevKitC_1
#   board names: esp32_S3_DevKitC_1, esp32_S3_DevKitC_1_breadboard,
#                esp32_p4_function_ev, m5stack_cores3

idf.py menuconfig          # Wi-Fi / LLM / IM tokens / search keys / timezone live under "Basic Demo Config"
idf.py build
idf.py -p /dev/cu.usbmodem2101 flash monitor
idf.py fullclean
```

Pre-commit (run `pre-commit install` once) enforces: Espressif copyright headers, `astyle_py` (astyle 3.4.7, rules in `.gitlab/ci/astyle-rules.yml`), conventional commit subjects ≥15 chars / body line ≤200, codespell with `codespell-ignore-list`, trailing-whitespace, branch-name pattern `<scope>/<topic>` (no uppercase, exactly one slash). The `tools/format.sh` reference for astyle version is in the pre-commit config — keep them in sync if upgrading.

Online flashing of supported boards is available at https://esp-claw.com/en/flash/ — no local toolchain needed; useful for verifying that a board's `board_*.yaml` files are correct before deeper work.

## Big-picture architecture

`basic_demo/main/main.c` boots in this order: NVS → settings → timezone → board manager → emote (if LCD) → FATFS mount at `/fatfs` → Wi-Fi + captive HTTP config portal → `app_claw_start()`. The portal stays up even after STA connects, and `basic_demo_wifi_*` falls back to AP after `BASIC_DEMO_WIFI_MAX_RETRY` STA failures.

`app_claw_start()` (`main/app_claw.c`) is the single place where modules and capability groups are wired:

```
claw_event_router  ── inbound IM event → session_id → claw_core
claw_core          ── LLM agent loop (tool iterations, max 20)
   ├── context providers (ordered):
   │     profile_memory → long_term_memory → session_history →
   │     skills_list → active_skill_docs → cap_tools → lua_async_jobs → time
   ├── completion observers (cap_lua honesty observer)
   └── call_cap → claw_cap_call_from_core → registered cap groups
claw_skill         ── activate_skill / deactivate_skill, with deactivate guards
claw_memory        ── /fatfs/sessions, /fatfs/memory/MEMORY.md, async extract
claw_cap           ── capability registry, LLM-visible group filter
cap_scheduler      ── /fatfs/scheduler/schedules.json, persists after fire
```

The agent's "tools" are NOT one flat list. Capabilities (`cap_*`) are organized into groups; only groups in `BASIC_DEMO_LLM_VISIBLE_GROUPS` (cap_files, cap_skill, cap_system, cap_lua, plus claw_memory in `MEMORY_MODE_FULL`) are exposed to the LLM at boot. The remaining IM / MCP / web_search / scheduler / router_mgr / session_mgr capabilities are surfaced through **skills** — the LLM calls `activate_skill` to load their docs into context, which in turn unlocks the relevant capability group. After a task finishes the LLM is expected to call `deactivate_skill`. This is the central pattern: keep the prompt small, let the model pull in docs on demand.

`cap_lua_run` has a `claw_skill_register_deactivate_guard` blocker: deactivating the Lua skill while async Lua jobs are running returns `ESP_ERR_INVALID_STATE` with a remediation message telling the model to call `lua_stop_all_async_jobs` first. This pattern (deactivate guard + remediation string) is reused for any skill that owns long-running state.

LLM backends (`components/claw_modules/claw_core/src/llm/backends/`):
- `openai_compatible` — covers OpenAI, Qwen / DashScope-compatible, DeepSeek, custom OpenAI-shaped endpoints
- `anthropic` — Claude
- `custom` — escape hatch
The runtime (`claw_llm_runtime.c`) speaks a single internal message format and a media pipeline (`media/claw_media_pipeline.c`) that downscales/transcodes camera/IM-attachment images before they reach the model.

## FATFS layout (filesystem contract)

The demo expects this layout under `/fatfs` (auto-created on first boot, source of truth at `application/basic_demo/fatfs_image/`):

```
/fatfs/sessions/                      # session history JSONL (max 20 msgs / 1024 chars)
/fatfs/memory/MEMORY.md               # long-term memory index + per-entry .md files
/fatfs/skills/skills_list.json + *.md # skill catalog and per-skill docs
/fatfs/scripts/                       # user Lua scripts; builtin scripts synced from components
/fatfs/router_rules/router_rules.json # event → cap routing
/fatfs/scheduler/schedules.json       # persisted scheduled tasks (rebased after first SNTP sync)
/fatfs/inbox/                         # IM attachment storage (cap ≤ 2 MB per file)
```

Two CMake-driven sync flows populate `fatfs_image/` from component subdirectories at build time:
- `basic_demo_enable_component_skills_sync` — concatenates each capability/lua-module's `skills/` into `fatfs_image/skills/`, generates `component_skills_manifest.json`. Source files go under `components/*/skills/*.md` and are picked up automatically.
- `basic_demo_enable_component_builtin_lua_sync` — same idea for `lua_scripts/` directories (built-in scripts under `components/lua_modules/*/lua_scripts/`). Output lives under `fatfs_image/scripts/builtin/` (kept out of git per `.gitignore`); manual maintenance is via `tools/sync_component_lua_scripts.py`.

If a skill or builtin script doesn't appear after editing, run `idf.py build` once — the sync only runs as part of the FATFS image target.

## Component organization

```
components/claw_modules/        # framework: core, event_router, skill, memory, cap registry
components/claw_capabilities/   # cap_* groups: IM (qq/tg/wechat/feishu), files, lua, mcp client/server,
                                # router_mgr, scheduler, session_mgr, skill_mgr, system, time,
                                # llm_inspect, web_search, cli, boards, im_attachment
components/lua_modules/         # Lua bindings exposed to /fatfs/scripts:
                                # audio, board_manager, button, camera, display, esp_painter,
                                # gpio, i2c, uart, adc, mcpwm, led_strip, lcd_touch, storage,
                                # delay, esp_heap, system, call_capability, event_publisher
application/basic_demo/         # the reference app
  boards/<board>/               # board_info.yaml, board_devices.yaml, board_peripherals.yaml,
                                # sdkconfig.defaults.board, setup_device.c (board-specific glue)
  main/skills/                  # demo-only skill markdown
  main/lua_scripts/             # demo-only Lua scripts (advance_*)
  fatfs_image/                  # FATFS source tree (gets flashed to "storage" partition)
  partitions_8MB.csv / 16MB.csv # selected via menuconfig
  tools/                        # board-manager / esp-idf patches, sync scripts
```

Each capability group registers itself via `cap_<name>_register_group()` in `init_capabilities()` of `app_claw.c`. To add a capability you create the component, expose `<name>_register_group()`, add it there, and (if it should be reachable by the LLM at boot) extend `BASIC_DEMO_LLM_VISIBLE_GROUPS` — otherwise expose it through a skill markdown that lists its tools.

## Adding a new board

1. Copy an existing `application/basic_demo/boards/<src>/` directory and rename.
2. Update `board_info.yaml` (chip target, name, description), `board_peripherals.yaml` (pins, buses), `board_devices.yaml` (codec / display / touch / camera / power roles), and `sdkconfig.defaults.board` (board-only Kconfig).
3. Implement `setup_device.c` for board-specific bring-up (LDO sequencing, codec power, optional UAC like the breadboard variant uses).
4. Run `idf.py gen-bmgr-config -c ./boards -b <new_board>` to generate the `tools/cmake`-consumed manifest.
5. Verify: `idf.py set-target esp32s3` (or `esp32p4`) → `idf.py build` → flash → check `/fatfs` mount in monitor.

`tools/cmake/board_manager_patch.cmake` and `tools/esp-idf.patch` are applied automatically (see `esp_idf_patch.cmake`); don't edit them lightly.

## What CI builds

`.gitlab-ci.yml` runs `pre-check` → `build` → `deploy`. The `build` stage uses `.gitlab/ci/build_apps.py` which discovers `application/basic_demo` and iterates per-board (matrix-style). PRs that pass include build artifacts (`*.bin`, `*.elf`, `*.map`, merged binary, size_info) for one week. There is no public unit-test job in the main pipeline; `components/claw_modules/claw_event_router/test_apps/` exists for local verification only.

## Repo-specific conventions

- **License headers**: every C/C++/Python file needs `SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD` + `SPDX-License-Identifier: Apache-2.0`. `check-copyright` enforces; new files need to be added to `.gitlab/ci/check_copyright_ignore.txt` only if exempt.
- **Branch naming**: `<scope>/<short-topic>`, lowercase, exactly one slash (e.g. `feat/add-deepseek`, `doc/update-readme`).
- **Commit messages**: conventional commits, subject ≥ 15 chars; recent history (`feat(llm): add deepseek support`, `Feat/add p4 ev`) is the canonical style.
- **CHANGELOG.md**: hand-curated, grouped by `## YYYY-MM-DD` with `### Feature/Fix/Refactor` subsections. Update it in the same commit as the user-visible change — there is no auto-generation.
- **Code style**: astyle 3.4.7 with the rules in `.gitlab/ci/astyle-rules.yml`. Don't reformat unrelated files in a PR.

## Reference docs site

`docs/` is an Astro project (`pnpm` workspace) that builds https://esp-claw.com/. It also hosts the in-browser flasher (`docs/src/flash-tool/`). When you change board configurations or user-facing capability docs, the matching markdown under `docs/src/content/` usually needs an update too — but **only when explicitly asked**, since the docs site has its own release cadence.
