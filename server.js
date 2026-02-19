#!/usr/bin/env node
// MCP server that wraps pixtool.exe for GPU capture workflows.
// Exposes a "programmatic-capture" tool that uses pixtool to launch any D3D12
// app and wait for it to trigger a capture via the PIX API.
//
// Usage (stdio transport):
//   node server.js
//
// Requires PIX for Windows to be installed.

import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { z } from "zod";
import { execFile } from "node:child_process";
import { promisify } from "node:util";
import path from "node:path";
import fs from "node:fs";

import { fileURLToPath } from "node:url";

const execFileAsync = promisify(execFile);

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
const PIXTOOL_PATH = process.env.PIXTOOL_PATH ?? findPixtool();

/** Auto-discover pixtool.exe from the latest installed PIX version. */
function findPixtool() {
  const pixRoot = String.raw`C:\Program Files\Microsoft PIX`;
  if (!fs.existsSync(pixRoot)) return "pixtool.exe"; // fall back to PATH
  const versions = fs.readdirSync(pixRoot).sort();
  for (let i = versions.length - 1; i >= 0; i--) {
    const candidate = path.join(pixRoot, versions[i], "pixtool.exe");
    if (fs.existsSync(candidate)) return candidate;
  }
  return "pixtool.exe"; // fall back to PATH
}

const __dirname = path.dirname(fileURLToPath(import.meta.url));

const DEFAULT_CAPTURES_DIR = path.resolve(__dirname, "captures");

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

/** Run pixtool with the given argument tokens and return combined output. */
async function runPixtool(args, timeoutMs = 120_000) {
  const { stdout, stderr } = await execFileAsync(PIXTOOL_PATH, args, {
    timeout: timeoutMs,
    windowsHide: true,
  });
  return (stdout + "\n" + stderr).trim();
}

// ---------------------------------------------------------------------------
// MCP Server
// ---------------------------------------------------------------------------
const server = new McpServer({
  name: "mcp-pixtool",
  version: "1.0.0",
});

server.tool(
  "programmatic-capture",
  `Launch a D3D12 executable under PIX instrumentation via pixtool.exe and wait for the app to programmatically trigger a GPU capture using the PIX API (PIXGpuCaptureNextFrames or PIXBeginCapture / PIXEndCapture).

pixtool collects all programmatic captures until the app exits, then saves the .wpix files to the output directory. The captures can be opened in PIX for analysis.

Parameters:
  - exe: Path to the D3D12 executable to capture.
  - outputDir (optional): Directory where .wpix capture files will be saved. Defaults to 'captures/'.
  - workingDirectory (optional): Working directory for the executable.
  - commandLine (optional): Extra command-line arguments for the executable.`,
  {
    exe: z
      .string()
      .describe("Absolute path to the D3D12 executable to capture."),
    outputDir: z
      .string()
      .optional()
      .describe(
        "Directory where .wpix capture files will be saved. Defaults to the 'captures' subdirectory."
      ),
    workingDirectory: z
      .string()
      .optional()
      .describe("Working directory for the target executable."),
    commandLine: z
      .string()
      .optional()
      .describe("Extra command-line arguments passed to the executable."),
  },
  async ({ exe, outputDir, workingDirectory, commandLine }) => {
    const outDir = outputDir ?? DEFAULT_CAPTURES_DIR;

    if (!fs.existsSync(exe)) {
      return {
        content: [
          {
            type: "text",
            text: `Error: executable not found at "${exe}".`,
          },
        ],
        isError: true,
      };
    }

    if (!fs.existsSync(outDir)) {
      fs.mkdirSync(outDir, { recursive: true });
    }

    // Record existing .wpix files so we can identify new ones
    const existingFiles = new Set(
      fs.readdirSync(outDir).filter((f) => f.endsWith(".wpix"))
    );

    // Build pixtool command:
    //   pixtool launch <exe> [opts] programmatic-capture --until-exit save-all-captures <dir>
    const args = [];

    args.push("launch", exe);
    if (workingDirectory) {
      args.push(`--working-directory=${workingDirectory}`);
    }
    if (commandLine) {
      args.push(`--command-line=${commandLine}`);
    }

    args.push("programmatic-capture", "--until-exit");
    args.push("save-all-captures", outDir);

    try {
      const output = await runPixtool(args, 300_000);

      // Find new .wpix files
      const allFiles = fs.readdirSync(outDir).filter((f) => f.endsWith(".wpix"));
      const newFiles = allFiles.filter((f) => !existingFiles.has(f));

      const summary = [
        `Capture completed`,
        `  Target      : ${exe}`,
        `  Output dir  : ${outDir}`,
        `  Captures    : ${newFiles.length} file(s)`,
        ...newFiles.map((f) => `    - ${f}`),
        "",
        "--- pixtool output ---",
        output,
      ].join("\n");

      return {
        content: [{ type: "text", text: summary }],
        isError: newFiles.length === 0,
      };
    } catch (err) {
      return {
        content: [
          {
            type: "text",
            text: `pixtool failed:\n${err.message}\n\nstdout: ${err.stdout ?? ""}\nstderr: ${err.stderr ?? ""}`,
          },
        ],
        isError: true,
      };
    }
  }
);

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------
const transport = new StdioServerTransport();
await server.connect(transport);
