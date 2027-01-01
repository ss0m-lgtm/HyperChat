# GitHub Repository Metadata & Release Copy

## Repository Name
`HyperChat`

## Short Description (GitHub "About" field - under 350 chars)
1.8 MB native C++20 Win32 local AI client (~9 MB idle RAM, 0% GPU). Beats Electron apps with Swarm v2 multi-wave agents, 4K-8K Code Pager, Computer Use + Git Worktrees, on-demand /skills, 1-click MCP, Vision Studio, local Voice STT/TTS, Hyper Web preview, and true offline mode.

## Topics / Tags
`local-llm` `llama-cpp` `cpp20` `win32` `ai-agents` `swarm` `mcp` `stable-diffusion` `whisper` `offline-ai` `lightweight` `windows` `vulkan` `gguf`

## GitHub Pages Setup
- Settings -> Pages -> Source: `Deploy from a branch`
- Branch: `main` / Folder: `/docs`
- Live landing page file: `docs/index.html`

## Release v1.0.0 Title
`Hyper Chat v1.0.0 - Factory-Fresh Native Win32 Release`

## Release v1.0.0 Notes
Factory-fresh standalone build of Hyper Chat for Windows x64.

### What is inside `HyperChat-v1.0.0-win64.zip`
- `HyperChat.exe` (~1.8 MB standalone static-CRT C++20 Win32 binary, zero third-party DLLs)
- `README.md`
- `LICENSE` (MIT)

### Factory-Fresh Guarantee
- Zero pre-installed skills (`skills/` starts empty)
- Zero pre-baked settings, chat history, or personal paths (hardware auto-detected on first launch)
- Zero bundled browsers, Electron runtimes, Python environments, or telemetry
- Measured idle footprint: ~9.1 MB working set (~3.5 MB private RAM), 0% GPU, 0 MB VRAM, 0 extra background processes

### Highlights
- **Hyper Mode**: toggle off all 6 visual effects for 0% UI overhead during heavy local inference.
- **Swarm v2**: multi-wave DAG sub-agent orchestration, tier auto-routing (`fast` / `coder` / `smart`), single VRAM swap across waves, shared KV-cache prefix, parallel file conflict guard, and live streaming worker cards.
- **Experimental Code Pager**: AST-lite repo maps, skeletons, symbol zoom, search, surgical patches, and observation masking so 4K-8K local models can work on multi-thousand-line codebases.
- **Computer Use + Git Worktrees**: 4 safety modes (`Turbo`, `Request Review`, `Closed Turbo`, `Closed Request`) with isolated Git worktree switching.
- **On-Demand `/skills`**: Antigravity-compatible `.md`, folder, `.zip`, `.rar`, and `.7z` skill installer. Zero tokens spent until you explicitly invoke `/skillname`.
- **Easy MCP + Built-in Web Access**: 1-click MCP gallery, clipboard JSON import (Claude Desktop / Cursor format), real stdio + HTTP JSON-RPC 2.0 client.
- **Vision Studio**: built-in image and video generation via `sd-cli.exe` with auto LLM VRAM pause and 0 idle overhead.
- **Voice STT & TTS**: in-app Whisper.cpp + Windows SAPI5 / Piper neural voice support with composer mic and per-message playback.
- **Hyper Web**: zero-idle-overhead built-in preview browser that loads 0 DLLs until you click Preview on an HTML/code block.
- **100% Offline Mode**: automatic OS Wi-Fi detection plus manual offline switch; local loopback models, Vision, Voice, Code Pager, and local MCP continue working offline.
- **Universal Hardware Auto-Optimizer + Experimental Hyper-Engine**: automatic DXGI GPU/VRAM/RAM/AVX2 tuning for `llama-server.exe` plus opt-in support for custom `hyper-engine.exe`.
