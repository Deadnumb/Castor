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
QUERIES_HEADER_PATH = SHIM_ROOT / "ts_highlight_queries.h"
MANIFEST_VERSION = 2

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
    if data.get("version") != MANIFEST_VERSION:
        return False
    if data.get("tags") != _expected_tags():
        return False
    if not QUERIES_HEADER_PATH.is_file():
        return False
    query_files = data.get("query_files")
    if not isinstance(query_files, list) or not query_files:
        return False
    for rel in query_files:
        if not (REPO_ROOT / rel).is_file():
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
    expected_marker = f"{tag}:v{MANIFEST_VERSION}"

    if not force and repo_dir.is_dir() and tag_marker.is_file():
        if tag_marker.read_text(encoding="utf-8").strip() == expected_marker:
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
                    ignore=shutil.ignore_patterns(".git", ".github", "bindings", "test", "corpus", "examples"),
                )
                tag_marker.write_text(expected_marker + "\n", encoding="utf-8")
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

QUERY_SOURCES: dict[str, list[tuple[str, str]]] = {
    "c": [("tree-sitter-c", "queries/highlights.scm")],
    "cpp": [
        ("tree-sitter-c", "queries/highlights.scm"),
        ("tree-sitter-cpp", "queries/highlights.scm"),
    ],
    "python": [("tree-sitter-python", "queries/highlights.scm")],
    "javascript": [
        ("tree-sitter-javascript", "queries/highlights.scm"),
        ("tree-sitter-javascript", "queries/highlights-jsx.scm"),
    ],
    "typescript": [
        ("tree-sitter-javascript", "queries/highlights.scm"),
        ("tree-sitter-typescript", "queries/highlights.scm"),
    ],
    "tsx": [
        ("tree-sitter-javascript", "queries/highlights.scm"),
        ("tree-sitter-javascript", "queries/highlights-jsx.scm"),
        ("tree-sitter-typescript", "queries/highlights.scm"),
    ],
    "rust": [("tree-sitter-rust", "queries/highlights.scm")],
    "go": [("tree-sitter-go", "queries/highlights.scm")],
    "json": [("tree-sitter-json", "queries/highlights.scm")],
    "bash": [("tree-sitter-bash", "queries/highlights.scm")],
    "yaml": [("tree-sitter-yaml", "queries/highlights.scm")],
    "css": [("tree-sitter-css", "queries/highlights.scm")],
    "toml": [("tree-sitter-toml", "queries/highlights.scm")],
}

# Supplementary patterns appended after upstream queries so numeric literals
# map to @number consistently across all built-in languages.
QUERY_APPEND: dict[str, str] = {
    "rust": "(integer_literal) @number\n(float_literal) @number\n",
}


def _emit_cpp_raw_literal(text: str) -> str:
    """Emit a C++ string literal split into <=8 KB chunks to stay under MSVC C2026."""
    if not text:
        return '""'
    delim = "CASTOR_TSQ"
    while f"){delim}\"" in text:
        delim += "_"
    chunks: list[str] = []
    pos = 0
    chunk_size = 8000
    while pos < len(text):
        part = text[pos : pos + chunk_size]
        chunks.append(f'R"{delim}({part}){delim}"')
        pos += chunk_size
    return "\n    ".join(chunks)


def _write_if_changed(path: Path, content: str) -> None:
    if path.is_file() and path.read_text(encoding="utf-8") == content:
        return
    path.write_text(content, encoding="utf-8")


def _generate_queries_header(manifest_languages: list[dict[str, object]]) -> list[str]:
    SHIM_ROOT.mkdir(parents=True, exist_ok=True)
    lines: list[str] = [
        "// Generated by scripts/fetch_grammars.py. Do not edit manually.",
        "#pragma once",
        "",
        "#include <string_view>",
        "",
        "namespace castor::text::queries {",
        "",
    ]

    lang_ids: list[str] = []
    used_query_files: list[str] = []
    seen_query_files: set[str] = set()
    for lang in manifest_languages:
        lang_id = str(lang["id"])
        lang_ids.append(lang_id)
        parts: list[str] = []
        for repo_name, rel_scm in QUERY_SOURCES.get(lang_id, []):
            scm_path = GRAMMARS_ROOT / repo_name / rel_scm
            if not scm_path.is_file():
                raise RuntimeError(f"Missing highlight query for {lang_id}: {scm_path}")
            rel_posix = scm_path.relative_to(REPO_ROOT).as_posix()
            if rel_posix not in seen_query_files:
                seen_query_files.add(rel_posix)
                used_query_files.append(rel_posix)
            content = scm_path.read_text(encoding="utf-8").replace("\r\n", "\n").strip()
            if content:
                parts.append(content)
        extra = QUERY_APPEND.get(lang_id, "").strip()
        if extra:
            parts.append(extra)
        combined = "\n\n".join(parts) + ("\n" if parts else "")
        literal = _emit_cpp_raw_literal(combined)
        lines.append(f"inline constexpr std::string_view k_{lang_id} =")
        lines.append(f"    {literal};")
        lines.append("")

    lines.append("inline std::string_view highlightQueryFor(std::string_view langId)")
    lines.append("{")
    for lang_id in lang_ids:
        lines.append(f'    if (langId == "{lang_id}") return k_{lang_id};')
    lines.append("    return {};")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace castor::text::queries")
    lines.append("")

    _write_if_changed(QUERIES_HEADER_PATH, "\n".join(lines))
    return used_query_files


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
                _write_if_changed(shim_file, f'#include "{inc_rel.as_posix()}"\n')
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
        "version": MANIFEST_VERSION,
        "tags": _expected_tags(),
        "queries_header": QUERIES_HEADER_PATH.relative_to(REPO_ROOT).as_posix(),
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
    manifest["query_files"] = _generate_queries_header(manifest["languages"])  # type: ignore[arg-type]
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"[grammars] ready: {len(manifest['languages'])} grammars recorded in manifest.json", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
