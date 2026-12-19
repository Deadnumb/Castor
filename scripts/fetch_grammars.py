#!/usr/bin/env python3
"""Fetch pinned official tree-sitter grammar repositories into build/deps/.

Clones shallow single-tag checkouts using git and records the resolved C source
files in build/deps/tree-sitter-grammars/manifest.json. Subsequent invocations
exit immediately when the manifest matches all pinned tags and files exist.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
GRAMMARS_ROOT = REPO_ROOT / "build" / "deps" / "tree-sitter-grammars"
SHIM_ROOT = REPO_ROOT / "build" / "g"
MANIFEST_PATH = GRAMMARS_ROOT / "manifest.json"

PINNED_REPOS: list[dict[str, object]] = [
    {
        "dir": "tree-sitter-c",
        "repo": "https://github.com/tree-sitter/tree-sitter-c.git",
        "tag": "v0.24.2",
        "languages": [{"id": "c", "symbol": "tree_sitter_c", "src": "src"}],
    },
    {
        "dir": "tree-sitter-cpp",
        "repo": "https://github.com/tree-sitter/tree-sitter-cpp.git",
        "tag": "v0.23.4",
        "languages": [{"id": "cpp", "symbol": "tree_sitter_cpp", "src": "src"}],
    },
    {
        "dir": "tree-sitter-python",
        "repo": "https://github.com/tree-sitter/tree-sitter-python.git",
        "tag": "v0.25.0",
        "languages": [{"id": "python", "symbol": "tree_sitter_python", "src": "src"}],
    },
    {
        "dir": "tree-sitter-javascript",
        "repo": "https://github.com/tree-sitter/tree-sitter-javascript.git",
        "tag": "v0.25.0",
        "languages": [{"id": "javascript", "symbol": "tree_sitter_javascript", "src": "src"}],
    },
    {
        "dir": "tree-sitter-typescript",
        "repo": "https://github.com/tree-sitter/tree-sitter-typescript.git",
        "tag": "v0.23.2",
        "languages": [
            {"id": "typescript", "symbol": "tree_sitter_typescript", "src": "typescript/src"},
            {"id": "tsx", "symbol": "tree_sitter_tsx", "src": "tsx/src"},
        ],
    },
    {
        "dir": "tree-sitter-rust",
        "repo": "https://github.com/tree-sitter/tree-sitter-rust.git",
        "tag": "v0.24.2",
        "languages": [{"id": "rust", "symbol": "tree_sitter_rust", "src": "src"}],
    },
    {
        "dir": "tree-sitter-go",
        "repo": "https://github.com/tree-sitter/tree-sitter-go.git",
        "tag": "v0.25.0",
        "languages": [{"id": "go", "symbol": "tree_sitter_go", "src": "src"}],
    },
    {
        "dir": "tree-sitter-json",
        "repo": "https://github.com/tree-sitter/tree-sitter-json.git",
        "tag": "v0.24.8",
        "languages": [{"id": "json", "symbol": "tree_sitter_json", "src": "src"}],
    },
    {
        "dir": "tree-sitter-bash",
        "repo": "https://github.com/tree-sitter/tree-sitter-bash.git",
        "tag": "v0.25.1",
        "languages": [{"id": "bash", "symbol": "tree_sitter_bash", "src": "src"}],
    },
    {
        "dir": "tree-sitter-yaml",
        "repo": "https://github.com/tree-sitter-grammars/tree-sitter-yaml.git",
        "tag": "v0.7.2",
        "languages": [{"id": "yaml", "symbol": "tree_sitter_yaml", "src": "src"}],
    },
    {
        "dir": "tree-sitter-css",
        "repo": "https://github.com/tree-sitter/tree-sitter-css.git",
        "tag": "v0.25.0",
        "languages": [{"id": "css", "symbol": "tree_sitter_css", "src": "src"}],
    },
    {
        "dir": "tree-sitter-toml",
        "repo": "https://github.com/tree-sitter-grammars/tree-sitter-toml.git",
        "tag": "v0.7.0",
        "languages": [{"id": "toml", "symbol": "tree_sitter_toml", "src": "src"}],
    },
]


def _expected_tags() -> dict[str, str]:
    return {str(entry["dir"]): str(entry["tag"]) for entry in PINNED_REPOS}


def _manifest_is_valid() -> bool:
    if not MANIFEST_PATH.is_file():
        return False
    try:
        data = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return False
    if data.get("tags") != _expected_tags():
        return False
    languages = data.get("languages")
    if not isinstance(languages, list) or not languages:
        return False
    for lang in languages:
        if not isinstance(lang, dict):
            return False
        for rel in lang.get("sources", []):
            if not (REPO_ROOT / rel).is_file():
                return False
        shims = lang.get("shims")
        if not isinstance(shims, list) or not shims:
            return False
        for rel in shims:
            if not (REPO_ROOT / rel).is_file():
                return False
    return True


def _clone_repo(entry: dict[str, object], force: bool) -> None:
    repo_dir = GRAMMARS_ROOT / str(entry["dir"])
    tag = str(entry["tag"])
    tag_marker = repo_dir / ".castor_tag"

    if not force and repo_dir.is_dir() and tag_marker.is_file():
        if tag_marker.read_text(encoding="utf-8").strip() == tag:
            return

    if repo_dir.exists():
        shutil.rmtree(repo_dir, ignore_errors=True)

    # Clone into a short temp directory first so Git packfile paths never hit Windows MAX_PATH.
    attempts: list[list[str]] = [
        ["-c", "core.longpaths=true"],
        ["-c", "core.longpaths=true", "-c", "http.sslBackend=schannel"],
        ["-c", "core.longpaths=true", "-c", "http.sslBackend=schannel"],
    ]
    last_err = ""
    for idx, extra_flags in enumerate(attempts, 1):
        with tempfile.TemporaryDirectory(prefix="ctsg_") as tmp_root:
            tmp_dst = Path(tmp_root) / "r"
            cmd = [
                "git",
                *extra_flags,
                "clone",
                "--depth",
                "1",
                "--branch",
                tag,
                "--single-branch",
                str(entry["repo"]),
                str(tmp_dst),
            ]
            print(f"[grammars] cloning {entry['dir']} @ {tag} (attempt {idx}/{len(attempts)})", flush=True)
            res = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
            if res.returncode == 0:
                shutil.copytree(
                    tmp_dst,
                    repo_dir,
                    ignore=shutil.ignore_patterns(".git", ".github", "bindings", "queries", "test", "corpus", "examples"),
                )
                tag_marker.write_text(tag + "\n", encoding="utf-8")
                return
            last_err = (res.stderr or "").strip()
            print(f"[grammars] warn {entry['dir']} attempt {idx} failed: {last_err}", flush=True)
    raise RuntimeError(f"Failed to clone {entry['dir']} @ {tag}: {last_err}")


SHORT_PREFIXES = {
    "c": "c",
    "cpp": "cpp",
    "python": "py",
    "javascript": "js",
    "typescript": "ts",
    "tsx": "tsx",
    "rust": "rs",
    "go": "go",
    "json": "jsn",
    "bash": "sh",
    "yaml": "yml",
    "css": "css",
    "toml": "tml",
}


def _collect_manifest() -> dict[str, object]:
    SHIM_ROOT.mkdir(parents=True, exist_ok=True)
    languages: list[dict[str, object]] = []
    for entry in PINNED_REPOS:
        repo_dir = GRAMMARS_ROOT / str(entry["dir"])
        for lang in entry["languages"]:  # type: ignore[index]
            lang_id = str(lang["id"])
            src_dir = repo_dir / str(lang["src"])
            parser_c = src_dir / "parser.c"
            if not parser_c.is_file():
                raise RuntimeError(f"Missing parser.c for {lang_id}: {parser_c}")
            sources = [parser_c.relative_to(REPO_ROOT).as_posix()]
            scanner_c = src_dir / "scanner.c"
            scanner_cc = src_dir / "scanner.cc"
            if scanner_c.is_file():
                sources.append(scanner_c.relative_to(REPO_ROOT).as_posix())
            elif scanner_cc.is_file():
                raise RuntimeError(
                    f"Grammar {lang_id} at {entry['tag']} uses C++ scanner.cc; expected pure C scanner.c"
                )

            # Emit short-path wrapper units so MSVC object paths stay under Windows MAX_PATH.
            prefix = SHORT_PREFIXES[lang_id]
            shims: list[str] = []
            for src_rel in sources:
                suffix = "p" if src_rel.endswith("/parser.c") else "s"
                shim_file = SHIM_ROOT / f"{prefix}_{suffix}.c"
                inc_rel = Path("..") / ".." / src_rel
                shim_file.write_text(f'#include "{inc_rel.as_posix()}"\n', encoding="utf-8")
                shims.append(shim_file.relative_to(REPO_ROOT).as_posix())

            languages.append(
                {
                    "id": lang_id,
                    "symbol": lang["symbol"],
                    "repo": entry["dir"],
                    "tag": entry["tag"],
                    "include_dir": src_dir.relative_to(REPO_ROOT).as_posix(),
                    "sources": sources,
                    "shims": shims,
                }
            )
    return {
        "version": 1,
        "tags": _expected_tags(),
        "languages": languages,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Fetch pinned tree-sitter grammars")
    parser.add_argument("--force", action="store_true", help="Re-clone all grammar repositories")
    args = parser.parse_args(argv)

    if not args.force and _manifest_is_valid():
        return 0

    GRAMMARS_ROOT.mkdir(parents=True, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        futures = [pool.submit(_clone_repo, entry, args.force) for entry in PINNED_REPOS]
        for fut in concurrent.futures.as_completed(futures):
            fut.result()

    manifest = _collect_manifest()
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"[grammars] ready: {len(manifest['languages'])} grammars recorded in manifest.json", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
