# Hyper Chat

**The 1.8 MB native C++20 Win32 local AI studio that uses ~9 MB RAM and 0% GPU at idle.**

No Electron. No Chromium. No Node.js. No Python. No Docker. No background GPU compositor eating the exact VRAM your local LLM needs.

Every popular local AI desktop app wraps a full web browser around a chat box and burns 350-900 MB of RAM plus GPU memory before you type a single token. **Hyper Chat** is a single static-CRT Windows executable (`HyperChat.exe`, ~1.8 MB) built directly on Win32, GDI/GDI+, WinHTTP, and DXGI - engineered so 100% of your hardware goes to inference instead of UI bloat.

[Live GitHub Pages Showcase](https://ss0m-lgtm.github.io/HyperChat/) | [Download v1.2.0](https://github.com/ss0m-lgtm/HyperChat/releases/latest) | [Build from Source](#build-from-source)

![Hyper Chat Task Manager Proof - 2.3 MB UI RAM, 0% GPU, 28.26 tok/s on Qwen3.5 9B](docs/screenshot-proof.png)

*Live Windows Task Manager proof: `HyperChat.exe` uses **2.3 MB RAM** and **0% GPU** (`128.7 MB` combined with `hyper-engine.exe` serving `Qwen3.5 9B Q4_K_M` at **28.26 tok/s** with tool use and file attachments - less than half of Discord's RAM right above it).*

---

## Why Hyper Chat Beats Every Other Local AI App

| Capability | Hyper Chat (Win32 C++20) | LM Studio (Electron) | Jan / AnythingLLM / Cherry Studio | Open WebUI + Browser |
| :--- | :--- | :--- | :--- | :--- |
| **App Binary / Install Size** | **~1.8 MB single `.exe`** | ~450-600 MB | ~250-500 MB | ~1-2 GB (Docker + Browser) |
| **Idle RAM Usage** | **~9.1 MB (~3.5 MB private)** | ~450-800 MB | ~350-650 MB | ~600-1,200 MB |
| **Idle GPU / VRAM Usage** | **0% GPU / 0 MB VRAM** | Browser GPU compositor | Browser GPU compositor | Browser GPU compositor |
| **Zero-Overhead UI Mode** | **Hyper Mode** (6 visual toggles off = 0% UI overhead) | No | No | No |
| **Multi-Wave Agent Swarming** | **Swarm v2** (DAG waves, tier auto-routing, single VRAM swap, write-conflict guard) | No | Basic / single agent | Basic pipelines |
| **4K-8K Large-Codebase Coding** | **Code Pager** (AST-lite maps, skeletons, symbol zoom, search, surgical patch, masking) | No | Full-file dumps | Full-file dumps |
| **Computer Use + Git Worktrees** | **4 Security Modes + Git Worktree Switcher** (`Turbo`, `Request Review`, `Closed Turbo`, `Closed Request`) | No | Partial / plugin | No |
| **On-Demand Skills** | **Zero-token `/skills`** (Antigravity `.md`, folder, `.zip`, `.rar`, `.7z` installer) | No | System prompt bloat | Manual prompts |
| **MCP Servers** | **1-Click Gallery + Clipboard JSON Import** (stdio + HTTP JSON-RPC 2.0) | Manual JSON | Partial | Partial |
| **Built-in Image & Video Gen** | **Vision Studio** (`sd-cli.exe` Vulkan/CPU, auto-pauses LLM VRAM, 0 idle overhead) | No | No | External ComfyUI/A1111 |
| **Built-in Voice STT & TTS** | **Whisper.cpp + Windows SAPI5 / Piper** (0 MB idle, 100% offline capable) | No | Limited | Browser API / external |
| **Built-in HTML/Code Preview** | **Hyper Web** (lazy WebView2 loads 0 DLLs until you click Preview) | No | Always-on Chromium | Browser tab |
| **True Offline Airgap Mode** | **Auto Wi-Fi Detection + Manual Airgap Toggle** (loopback always works) | Partial | Partial | Localhost only |
| **Multi-Device Model Pool + Compare** | **N-Slot GPU / iGPU / CPU Pool + 2-3 Col Arena** (parallel TTFT, tok/s, fastest badge, concurrent multi-job chats) | Single model | Single model | Manual |
| **Multimodal VLM + Per-Model Presets** | **Auto `--mmproj` VLM Image Chat + Per-Model Overrides** (`ctx`, `ngl`, device, backend, sampling) | Partial | Partial | Partial |
| **Custom Engine Support** | **`llama-server.exe` + Opt-in Experimental `hyper-engine.exe`** | Closed runtime | llama.cpp / Cortex | Remote API only |
| **Telemetry / Accounts** | **Zero telemetry, zero accounts, factory-fresh** | Closed source / telemetry | Account prompts / updates | Account DB required |

> **Real-world impact on 8 GB RAM / 8 GB VRAM machines:** Switching from a browser or Electron UI to Hyper Chat immediately frees **450-800 MB of system RAM and GPU compositor overhead**, letting you fit larger context windows, higher quants, or keep more layers offloaded on GPU without spilling to slow system RAM.

---

## Core Architecture: Zero Idle Overhead

Every heavy feature in Hyper Chat is **strictly lazy-loaded**. If you are not actively using a subsystem right now, it consumes **0 bytes of RAM, 0 DLLs, and 0 child processes**:

- **Hyper Web (`src/hyper_web.hpp`):** Built-in preview browser for HTML/code blocks using raw COM vtables for `EmbeddedBrowserWebView.dll`. Zero browser DLLs or processes exist at idle; everything tears down cleanly when you close the preview.
- **Vision Studio (`src/vision_engine.hpp`, `src/vision_panel.hpp`):** Full image and video studio powered by `stable-diffusion.cpp` (`sd-cli.exe`), with 1-click engine/model downloads, presets (`SD 1.5`, `SDXL`, `FLUX`, `Wan` video), and automatic LLM VRAM pause on low-VRAM GPUs. Consumes 0 MB until you click Generate.
- **Local Voice STT & TTS (`src/voice_engine.hpp`):** Composer microphone button (`waveIn*` 16 kHz PCM -> `whisper-cli.exe`) and assistant message `Speak`/`Stop` playback via zero-download Windows SAPI5 or optional Piper neural ONNX voices. Zero audio devices or processes exist until triggered.
- **Software Full-Color Emoji Atlas (`src/emoji_render.hpp`):** Lazy Direct2D software + DirectWrite + WIC cached glyph atlas. Zero GPU/VRAM usage, and `d2d1.dll` is not even loaded until a message contains an emoji.
- **Job-Object Process Hygiene:** Every spawned child process (`llama-server.exe`, `hyper-engine.exe`, stdio MCP servers, `sd-cli.exe`, `whisper-cli.exe`) is bound to a Windows Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) so nothing can ever leak as an orphan process on exit or crash.

---

## Features Built for Real Local Power Users

### 1. Hyper Mode & Ultra-Fast Native UI
- Clean 1:1 Llama Chat layout: Dark/Light/System themes, accent colors, resizable windows, collapsible sidebar, optional Conversation Tabs, `Ctrl+K` instant search, collapsible `Reasoning` accordion, and **collapsible code blocks** (closed by default so large snippets never hijack your scroll position, with `Show/Hide`, `Preview`, `Save`, and `Copy`).
- **Hyper Mode:** Turn off all 6 visual effects (smooth scroll, transitions, sidebar pulse, hover highlights, rounded AA, rich surfaces) in **Settings -> Appearance** to hit **0% UI overhead** during heavy inference.
- **Hyper Context:** One-click switch inside the reasoning picker that keeps replies ultra-concise to stretch 4K-8K context windows further.

### 2. Swarm v2 (Multi-Wave Local Agent Orchestration)
Turn a single local GPU into a coordinated multi-agent team without blowing up VRAM:
- **DAG Wave Scheduling (`depends_on`):** Topologically schedules tasks into parallel waves and runs all waves inside a single VRAM swap cycle.
- **Tier Auto-Routing (`fast` / `coder` / `smart`):** Automatically maps subtasks to your smallest fast model, coder model, or lead model.
- **Smart VRAM Pool & Multi-Slot Q8 KV:** Automatically uses `q8_0` KV cache on multi-slot worker pools (~50% KV VRAM reduction), supports same-model parallel slots, and auto-reaps idle workers after 120s.
- **Shared KV-Cache Prefix + `cache_prompt: true`:** Byte-identical shared prompt prefix across workers maximizes prompt-cache reuse.
- **Swarm Blackboard + `SwarmWriteGuard`:** Passes compact summaries between waves while preventing sibling workers in the same wave from overwriting each other's file edits.
- **Live Streaming Worker Cards + Lead Context Protection:** Streams worker progress live, breaks duplicate tool-call loops, and enforces strict Lead return budgets while archiving full outputs to `data/swarm_logs/`.

### 3. Experimental Code Pager (4K-8K Large-Codebase Coding Engine)
Small local models normally choke when trying to read 1,000+ line source files. Enable **Code Pager** in **Settings -> Agent & Tools** to unlock 5 token-budgeted C++20 native code tools (no Tree-sitter, no Python, no external DB):
- `code_map` - compact L0 repository map (files, line counts, top symbols)
- `code_skeleton` - L1 file skeleton keeping includes, structs/classes, and function signatures with exact `[L120-L185]` ranges (8-15x smaller than raw reads)
- `code_zoom` - L2 context capsule returning only the target symbol/line range plus referenced parent/local signatures
- `code_search` - fast case-insensitive workspace search skipping binaries and build folders
- `code_patch` - surgical unique-target in-place edits with CRLF/LF normalization (never rewrites whole files)
- Plus a **Smart `read_file` Guard** (auto-skeletonizes files >150 lines) and **Multi-Turn Observation Masking** (compresses older tool responses to 1-line receipts while preserving KV-cache prefix stability).

### 4. Computer Use + Git Worktrees + Strictly On-Demand `/skills`
- **4 Security Modes:** `Turbo` (full access), `Request Review` (full access with modal approval per action), `Closed Turbo` (workspace sandbox), and `Closed Request` (workspace sandbox + modal approval). Every approval modal shows which agent/model is requesting the action.
- **Git Worktrees as Workspaces:** Click the Workspace/Worktree pill at the bottom of the sidebar to switch Git worktrees, spin up a new isolated branch worktree for an agent task, or remove finished worktrees without leaving Hyper Chat.
- **Strictly On-Demand `/skills`:** Hyper Chat injects **zero** skill text into your prompt by default. Type `/` in the composer to autocomplete and load only the one skill you want. Install Antigravity-compatible `.md` files, whole skill folders (`SKILL.md` + companion files), multi-skill packs, or `.zip` / `.rar` / `.7z` archives via button or drag-and-drop.

### 5. 1-Click MCP, Built-in Web Access & True Offline Airgap
- **Easy MCP Setup (`Settings -> MCP`):** Install popular local (`npx`/`uvx`) or remote HTTP MCP servers in 1 click, paste standard Claude Desktop / Cursor JSON directly from clipboard, test connections live, and run real JSON-RPC 2.0 tools inside Lead and Swarm loops.
- **Offline Mode:** Automatically detects Windows network connectivity via `INetworkListManager` (cached 3s TTL) plus a manual **Offline mode** switch in **Settings -> General**. Remote requests fail in 0 ms and web search is removed from agent prompts, while local LLMs (`127.0.0.1`), Vision Studio, Voice, Code Pager, and local stdio MCP continue running 100% offline.

### 6. Universal Hardware Auto-Optimizer & Performance Lab
- Automatically detects GPU vendor, VRAM (via DXGI), system RAM, CPU cores, and AVX2 support on first run.
- Includes full **Performance & Offloading Lab** (`Settings -> Performance`): GPU layer count (`-ngl`), Vulkan / Hybrid / CPU offload, KV cache quantization (`f16` / `q8_0` / `q4_0`), KV/op offload toggles, `--fit` VRAM spill, MoE CPU offload, custom `-ot` tensor overrides, `dio`/`mmap`/`mlock`, `-cram` cap, CPU threads/batch/priority/poll, Flash Attention, and n-gram speculative decoding.
- Includes **Polaris Turbo Vulkan** auto-tuning for AMD RX 400/500 series GPUs and an opt-in **Experimental Hyper-Engine** card (`Settings -> Performance`) for users running custom [HyperEngine](https://github.com/ss0m-lgtm/HyperEngine) (`hyper-engine.exe`) builds with automatic fallback to `llama-server.exe`.

### 7. Multi-Device Model Pool, Side-by-Side Compare (Arena) & Concurrent Multi-Job
- **Multi-Device N-Slot Model Pool:** Detects all GPUs (`Vulkan0` dGPU, `Vulkan1` iGPU/secondary GPU) plus `CPU` via DXGI and runs multiple models simultaneously on separate ports (`port+2`, `port+3`, ...), all bound to the Windows Job Object so exiting leaves zero orphan processes.
- **Side-by-Side Compare (Arena):** Open **Compare** from the sidebar to run 2 or 3 models/devices/backends side-by-side in parallel (e.g. `HyperEngine` vs `llama.cpp`, or `dGPU` vs `CPU`) with floating dropdown selectors, live **TTFT**, **tok/s**, token counts, collapsible reasoning, and an automatic **FASTEST** winner badge.
- **Concurrent Multi-Job Chats:** Start a generation in Chat A, switch to Chat B (or route it to a running CPU/GPU Pool Slot), and run both concurrently with `0 ms` selective per-job Stop (`● N jobs` indicator in the sidebar).
- **Multimodal VLM (`--mmproj`) & Per-Model Presets:** Auto-detects matching `mmproj*.gguf` files (or pick one manually in `Settings -> Developer`), sends attached `.png/.jpg/.webp/.gif/.bmp` images as multimodal `image_url` payloads, and saves per-model `ctx`/`ngl`/device/backend/sampling presets alongside `presence_penalty`, `frequency_penalty`, `seed`, and `--split-mode`.

---

## Release Editions (v1.2.0)

Hyper Chat ships in 4 release archives on [GitHub Releases](https://github.com/ss0m-lgtm/HyperChat/releases/latest):

| Archive | Contents | Best For |
| :--- | :--- | :--- |
| **`factory.zip`** | `HyperChat.exe`, `README.md`, `LICENSE` (0 skills, 0 pre-bundled binaries/data) | Smallest possible factory-fresh download (~1.8 MB `.exe`) |
| **`basic.zip`** | Everything in `factory.zip` + starter `skills/`, `vision/` (`sd-cli.exe` + DLLs), `voice/` (`whisper-cli.exe` + DLLs), clean empty `data/` folder tree | Out-of-the-box Vision, Voice, and starter skills without downloading runtimes |
| **`full.zip`** | Everything in `basic.zip` + `hyper-engine.exe` | Maximum speed on Vulkan GPUs (includes optional Experimental Hyper-Engine) |
| **`source.zip`** | Everything in `full.zip` + full `src/` and `build.bat` | Full bundle plus complete C++20 source to inspect or rebuild locally |

Every archive ships clean with zero pre-baked `settings.json`, zero chat history, zero browser profiles, and zero personal paths.

### Quick Start
1. Download your preferred archive (`factory.zip`, `basic.zip`, `full.zip`, or `source.zip`) from [Releases](https://github.com/ss0m-lgtm/HyperChat/releases/latest) and extract anywhere.
2. Place `llama-server.exe` (from [llama.cpp releases](https://github.com/ggml-org/llama.cpp/releases)) inside `llama\llama-server.exe` next to `HyperChat.exe` (or enable Experimental `hyper-engine.exe` in `full.zip`/`source.zip`).
3. Launch `HyperChat.exe`, click **No model -> + Install / Download Models (HF)** to grab any GGUF model, and start chatting.

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Enter` | Send message (or newline when *Send message on Enter* is off) |
| `Shift+Enter` | Insert newline |
| `Ctrl+N` | New conversation |
| `Ctrl+K` | Search conversations |
| `Ctrl+,` | Open Settings |
| `Ctrl+B` | Toggle sidebar |
| `Esc` | Close popover or stop generation |

---

## Build from Source

Requires Windows 10/11 (x64) and Visual Studio 2022+ or Build Tools with **Desktop development with C++** (MSVC C++20 + Windows SDK). Zero third-party libraries or package managers required.

```bat
git clone https://github.com/ss0m-lgtm/HyperChat.git
cd HyperChat
build.bat
```

`build.bat` auto-detects Visual Studio via `vswhere.exe` and compiles `src\main.cpp` into a single static-CRT `HyperChat.exe` (~1.8 MB) using `/O2 /GL /std:c++20 /MT /LTCG`.

## Project Structure

```text
src/
  main.cpp              - Win32 app shell, chat renderer, composer, popovers, agent loop
  storage.hpp           - Factory settings, conversations, models, skills persistence
  hw_detect.hpp         - DXGI GPU/VRAM, RAM, CPU, AVX2 hardware auto-detection
  engine_manager.hpp    - llama-server & experimental hyper-engine lifecycle + VRAM pool
  agent_runtime.hpp     - Computer Use, ReviewGate, Swarm v2 DAG orchestrator, tool loop
  code_pager.hpp        - AST-lite codebase indexer + 5 low-context coding tools
  git_worktree.hpp      - Git worktree workspace listing, creation, and cleanup
  skill_installer.hpp   - Antigravity .md / folder / .zip / .rar / .7z skill installer
  mcp_client.hpp        - 1-click MCP catalog, JSON config import, HTTP + stdio JSON-RPC 2.0
  vision_engine.hpp     - stable-diffusion.cpp image/video generation + model downloads
  vision_panel.hpp      - Built-in Vision Studio UI
  voice_engine.hpp      - Whisper.cpp STT + Windows SAPI5 / Piper TTS engine & downloads
  hyper_web.hpp         - Zero-idle-overhead lazy WebView2 COM preview browser
  emoji_render.hpp      - Zero-GPU lazy Direct2D/DirectWrite/WIC color emoji atlas
  markdown_render.hpp   - Cached rich Markdown layout & inline formatting
  model_installer.hpp   - Live Hugging Face GGUF browser & downloader
  settings_window.hpp   - Full Simple/Advanced Settings window
  http_client.hpp       - WinHTTP SSE streaming + cached INetworkListManager offline guard
  ui_theme.hpp          - Theme engine, Hyper Mode surface switcher, vector icons
  json.hpp              - Zero-dependency C++20 JSON parser/serializer
```

## Credits

Built in collaboration with **Google Gemini** (`@gemini-code-assist` / Antigravity) - directed, designed, and tested on real hardware by `@ss0m-lgtm`.

## License

MIT - see [LICENSE](LICENSE).
