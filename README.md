# mcp-pixtool

An MCP (Model Context Protocol) server that wraps [pixtool.exe](https://devblogs.microsoft.com/pix/programmatic-capture/) to capture GPU frames from any D3D12 application using [PIX for Windows](https://devblogs.microsoft.com/pix/).

The server exposes a `programmatic-capture` tool that uses pixtool to launch a D3D12 app, wait for it to trigger a GPU capture via the PIX API, and save the resulting `.wpix` file. Captures can be opened in PIX for full analysis including screenshot thumbnails.

## Prerequisites

- Windows 10/11
- [PIX for Windows](https://devblogs.microsoft.com/pix/download/) installed
- [Node.js](https://nodejs.org/) 18+

To build the included sample app:
- Visual Studio 2022 (or MSBuild) with C++ workload
- [CMake](https://cmake.org/) 3.20+

## Setup

```powershell
npm install
```

The server auto-discovers `pixtool.exe` from the latest PIX version installed under `C:\Program Files\Microsoft PIX\`. To override, set the `PIXTOOL_PATH` environment variable:

```jsonc
{
  "servers": {
    "mcp-pixtool": {
      "type": "stdio",
      "command": "node",
      "args": ["${workspaceFolder}/server.js"],
      "env": {
        "PIXTOOL_PATH": "C:\\Program Files\\Microsoft PIX\\2601.15\\pixtool.exe"
      }
    }
  }
}
```

## Usage with VS Code

Add the server to `.vscode/mcp.json`:

```jsonc
{
  "servers": {
    "mcp-pixtool": {
      "type": "stdio",
      "command": "node",
      "args": ["${workspaceFolder}/server.js"]
    }
  }
}
```

Then ask Copilot (or any MCP client) to take a programmatic capture of a D3D12 app.

### Example prompt

> Take a PIX GPU capture of `samples/d3d12/build/Release/sample_d3d12.exe` and save it to the captures folder.

The MCP client will call the `programmatic-capture` tool, launch the app under pixtool, and wait for you to press SPACE (or for the app to trigger a capture programmatically). Once the app exits, the `.wpix` capture file is saved to the output directory.

## MCP Tool: `programmatic-capture`

Launches a D3D12 executable under PIX instrumentation via pixtool and waits for the app to trigger a capture using the PIX API (`PIXGpuCaptureNextFrames` or `PIXBeginCapture` / `PIXEndCapture`). All captures are saved as `.wpix` files.

| Parameter | Required | Description |
|---|---|---|
| `exe` | **Yes** | Absolute path to the D3D12 executable to capture. |
| `outputDir` | No | Directory for `.wpix` output. Defaults to `captures/`. |
| `workingDirectory` | No | Working directory for the executable. |
| `commandLine` | No | Extra command-line arguments for the executable. |

### How it works

1. pixtool launches the target app with GPU capture instrumentation
2. The app calls `PIXGpuCaptureNextFrames` (or `PIXBeginCapture` / `PIXEndCapture`) to trigger a capture
3. pixtool collects all programmatic captures until the app exits
4. Captures are saved as `.wpix` files to the output directory

> **Tip:** Use `PIXGpuCaptureNextFrames` for full Present-to-Present frame captures — this produces screenshot thumbnails visible in the PIX UI. `PIXBeginCapture` / `PIXEndCapture` captures arbitrary GPU work ranges which may not include a screenshot.

## Sample D3D12 app

A minimal spinning cube app is included to demonstrate PIX integration. It uses `PIXGpuCaptureNextFrames` with a timestamped filename (e.g. `sample_d3d12_2026-02-18_153528.wpix`). The app automatically exits after the first capture completes.

### Build

The WinPixEventRuntime NuGet package is downloaded automatically during CMake configure.

```powershell
cd samples/d3d12
cmake -B build -A x64
cmake --build build --config Release
```

### Interactive use

```powershell
# Launch under pixtool for capture
pixtool launch .\samples\d3d12\build\Release\sample_d3d12.exe ^
  programmatic-capture --until-exit ^
  save-all-captures .\captures
```

- **SPACE** — Trigger a GPU capture (app auto-exits after capture)
- **ESC** — Quit
