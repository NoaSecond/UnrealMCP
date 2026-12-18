#!/usr/bin/env python3
"""
Zero-dependency stdio-to-HTTP JSON-RPC 2.0 bridge for UnrealMCP.
Allows stdio-based MCP clients (Claude Desktop, Cursor, etc.) to connect
to the Unreal Engine 5.7 UnrealMCP HTTP server.
"""

import json
import os
import sys
import urllib.error
import urllib.request


UNREAL_MCP_URL = os.environ.get("UNREAL_MCP_URL", "http://127.0.0.1:8765/mcp")
REQUEST_TIMEOUT_SECONDS = float(os.environ.get("UNREAL_MCP_TIMEOUT", "30"))


def forward_to_unreal(payload: dict) -> dict | None:
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        UNREAL_MCP_URL,
        data=data,
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=REQUEST_TIMEOUT_SECONDS) as resp:
            raw = resp.read().decode("utf-8").strip()
            if not raw:
                return None
            return json.loads(raw)
    except urllib.error.HTTPError as exc:
        body = exc.read().decode("utf-8", errors="replace")
        return {
            "jsonrpc": "2.0",
            "id": payload.get("id"),
            "error": {
                "code": -32000,
                "message": f"HTTP {exc.code} from UnrealMCP server: {body}",
            },
        }
    except urllib.error.URLError as exc:
        return {
            "jsonrpc": "2.0",
            "id": payload.get("id"),
            "error": {
                "code": -32001,
                "message": (
                    f"Cannot reach UnrealMCP at {UNREAL_MCP_URL} ({exc.reason}). "
                    "Make sure Unreal Editor is running with the UnrealMCP plugin enabled."
                ),
            },
        }


def main() -> int:
    for line in sys.stdin:
        stripped = line.strip()
        if not stripped:
            continue

        try:
            payload = json.loads(stripped)
        except json.JSONDecodeError as exc:
            err_resp = {
                "jsonrpc": "2.0",
                "id": None,
                "error": {"code": -32700, "message": f"Invalid JSON on stdin: {exc}"},
            }
            sys.stdout.write(json.dumps(err_resp) + "\n")
            sys.stdout.flush()
            continue

        response = forward_to_unreal(payload)
        if response is not None and "id" in payload:
            sys.stdout.write(json.dumps(response, ensure_ascii=False) + "\n")
            sys.stdout.flush()

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
