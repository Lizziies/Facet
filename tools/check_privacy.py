#!/usr/bin/env python3
"""Privacy and secret scanner for Facet public exports and built binaries.

Usage:
  python tools/check_privacy.py --source <dir>
  python tools/check_privacy.py --binary <file1> [<file2> ...]
"""

import argparse
import os
import pathlib
import re
import struct
import subprocess
import sys

FORBIDDEN_EXTS = {
    ".exe", ".dll", ".pdb", ".log", ".dmp", ".mdmp", ".ini", ".key", ".pem",
    ".pfx", ".p12", ".env", ".bundle", ".sqlite", ".sqlite3", ".db", ".zip",
    ".7z", ".rar", ".bak", ".patch", ".idb", ".i64", ".aps", ".obj", ".ilk",
}

ALLOWED_HIDDEN = {
    ".gitignore",
    ".gitleaks.toml",
    ".github/workflows/release.yml",
    ".github/ISSUE_TEMPLATE/bug.yml",
    ".github/ISSUE_TEMPLATE/idea.yml",
    ".github/ISSUE_TEMPLATE/config.yml",
}

THIRD_PARTY_PREFIXES = ("lib/",)
OFL_LICENSES = {
    "loader/fonts/BricolageGrotesque-OFL.txt",
    "loader/fonts/InstrumentSerif-OFL.txt",
    "loader/fonts/JetBrainsMono-OFL.txt",
}
SCANNER_SELF = "tools/check_privacy.py"

RE_USER_PATH = re.compile(rb"(?:[A-Za-z]:[\\/]+Us" + rb"ers[\\/]+|[\\/]Us" + rb"ers[\\/][A-Za-z0-9._-]+)", re.I)
RE_RUNNER_PATH = re.compile(rb"[A-Za-z]:[\\/]+a[\\/]+[^\\/\s]+", re.I)
RE_APPDATA_PATH = re.compile(rb"(?:[\\/]App" + rb"Data[\\/]|App" + rb"Data[\\/](?:Local|Roaming|LocalLow))", re.I)
RE_APPDATA_WORD = re.compile(rb"app" + rb"data", re.I)
RE_APPDATA_SAFE = re.compile(rb"(?:FOLDERID_(?:Local|Roaming)App" + rb"Data|%LOCALAPP" + rb"DATA%|LOCALAPP" + rb"DATA)", re.I)
RE_USERS_WORD = re.compile(rb"\bus" + rb"ers\b", re.I)
# the game keeps one folder per account under "Minecraft Bedrock\Users"; the name is fixed, not personal
RE_USERS_SAFE = re.compile(rb'L"Minecraft Bedrock" / L"Us' + rb'ers"')
RE_EMAIL = re.compile(rb"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}")
RE_BINARY_EMAIL = re.compile(
    rb"[A-Za-z0-9._%+-]{2,}@[A-Za-z0-9-]{2,}\.(?:com|de|net|org|io|gg|eu|me|dev|app|info|uk|fr|nl|at|ch|xyz|edu|gov|ai|co)\b"
)
BINARY_ASSETS = {".ico", ".ttf", ".otf", ".png"}
RE_TOKENS = [
    ("github token", re.compile(rb"(?:gh[pousr]_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,})")),
    ("private key", re.compile(rb"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----")),
    ("aws key", re.compile(rb"(?:AKIA|ASIA)[0-9A-Z]{16}")),
    ("api key", re.compile(rb"(?:sk-[A-Za-z0-9_-]{20,}|AIza[0-9A-Za-z_-]{30,}|xox[baprs]-[0-9A-Za-z-]{10,})")),
    ("webhook", re.compile(rb"https://(?:discord(?:app)?\.com/api/webhooks|hooks\.slack\.com)/[^\s\"']+")),
    (
        "secret assignment",
        re.compile(rb"(?i)\b(?:password|passwd|api_key|apikey|access_token|auth_token|client_secret)\b\s*[:=]\s*[\"'][^\"']{8,}[\"']"),
    ),
]
RE_BINARY_PATH = re.compile(rb"[A-Za-z]:[\\/][^\x00\"'<>|]{2,}\.(?:pdb|cpp|hpp|cxx|cc|c|h|rc)\b", re.I)

GENERIC_IDENTITIES = {
    "user", "users", "admin", "administrator", "root", "default", "public",
    "system", "guest", "runner", "runneradmin", "github", "windows", "desktop",
}


def runtime_identities():
    ids = set()
    for var in ("USERNAME", "USER", "COMPUTERNAME"):
        val = os.environ.get(var, "").strip()
        if len(val) >= 4 and val.lower() not in GENERIC_IDENTITIES:
            ids.add(val.lower())
    profile = os.environ.get("USERPROFILE", "").strip()
    if profile:
        base = pathlib.Path(profile).name.strip()
        if len(base) >= 4 and base.lower() not in GENERIC_IDENTITIES:
            ids.add(base.lower())
    return sorted(ids)


def check_png_metadata(path: pathlib.Path, rel: str, findings: list[str]):
    data = path.read_bytes()
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        findings.append(f"{rel}: invalid PNG header")
        return
    i = 8
    while i + 8 <= len(data):
        ln, ctype = struct.unpack(">I4s", data[i : i + 8])
        if ctype in (b"tEXt", b"iTXt", b"zTXt"):
            findings.append(f"{rel}: PNG contains metadata chunk {ctype.decode('ascii')}")
        i += 12 + ln


def extract_strings(data: bytes, min_len: int = 4):
    for m in re.finditer(rb"[\x20-\x7e]{%d,}" % min_len, data):
        yield m.group(0)
    for m in re.finditer(rb"(?:[\x20-\x7e]\x00){%d,}" % min_len, data):
        yield m.group(0)[::2]


def scan_text_bytes(rel: str, data: bytes, identities: list[str], findings: list[str], is_third_party: bool, is_binary_asset: bool = False):
    low = data.lower()
    for ident in identities:
        ib = ident.encode("utf-8")
        iw = ident.encode("utf-16le")
        if ib in low or iw in low:
            findings.append(f"{rel}: contains local identity string")

    if RE_USER_PATH.search(data):
        findings.append(f"{rel}: contains Windows/Unix user path")
    if RE_APPDATA_PATH.search(data):
        findings.append(f"{rel}: contains AppData directory path")

    for name, pat in RE_TOKENS:
        if pat.search(data):
            findings.append(f"{rel}: matches {name}")

    is_self = rel == SCANNER_SELF
    is_license = rel in ("LICENSE", "tools/public-license.txt") or rel in OFL_LICENSES

    if not is_self and not is_binary_asset:
        stripped = RE_APPDATA_SAFE.sub(b"", data)
        if RE_APPDATA_WORD.search(stripped):
            findings.append(f"{rel}: unexpected AppData reference")

    if not is_third_party and not is_license and not is_self:
        if not is_binary_asset:
            for m in RE_USERS_WORD.finditer(RE_USERS_SAFE.sub(b"", data)):
                findings.append(f"{rel}: unexpected 'Users' occurrence")
                break
        email_pat = RE_BINARY_EMAIL if is_binary_asset else RE_EMAIL
        for m in email_pat.finditer(data):
            addr = m.group(0).decode("ascii", errors="replace").lower()
            if not addr.endswith("@users.noreply.github.com"):
                findings.append(f"{rel}: contains email address ({addr})")


def scan_git_history(root: pathlib.Path, identities: list[str], findings: list[str]):
    if not (root / ".git").exists():
        return
    proc = subprocess.run(
        ["git", "log", "--all", "--format=%H%x1f%an%x1f%ae%x1f%cn%x1f%ce%x1f%s"],
        cwd=root,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if proc.returncode != 0:
        return
    for line in proc.stdout.splitlines():
        if not line.strip():
            continue
        parts = line.split("\x1f")
        if len(parts) != 6:
            continue
        sha, an, ae, cn, ce, subj = parts
        short = sha[:8]
        for label, email in (("author", ae), ("committer", ce)):
            if not email.lower().endswith("@users.noreply.github.com"):
                findings.append(f"git commit {short}: non-noreply {label} email ({email})")
        combined = f"{an} {ae} {cn} {ce} {subj}".encode("utf-8", errors="ignore")
        if RE_USER_PATH.search(combined) or RE_APPDATA_PATH.search(combined):
            findings.append(f"git commit {short}: contains user or AppData path in metadata")
        for ident in identities:
            if ident in combined.decode("utf-8", errors="ignore").lower():
                findings.append(f"git commit {short}: contains local identity in metadata")
        for name, pat in RE_TOKENS:
            if pat.search(combined):
                findings.append(f"git commit {short}: matches {name} in metadata")


def scan_source(root: pathlib.Path) -> int:
    root = root.resolve()
    identities = runtime_identities()
    findings: list[str] = []
    files_scanned = 0

    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d != ".git"]
        for fname in filenames:
            full = pathlib.Path(dirpath) / fname
            rel = full.relative_to(root).as_posix()
            files_scanned += 1

            if full.is_symlink():
                findings.append(f"{rel}: symlink not allowed")
                continue

            if full.suffix.lower() in FORBIDDEN_EXTS:
                findings.append(f"{rel}: forbidden file extension ({full.suffix})")
                continue

            parts = pathlib.PurePosixPath(rel).parts
            if any(p.startswith(".") for p in parts) and rel not in ALLOWED_HIDDEN:
                findings.append(f"{rel}: disallowed hidden file or directory")

            if full.suffix.lower() == ".png":
                check_png_metadata(full, rel, findings)
                continue

            data = full.read_bytes()
            is_third_party = rel.startswith(THIRD_PARTY_PREFIXES)
            is_binary_asset = full.suffix.lower() in BINARY_ASSETS
            scan_text_bytes(rel, data, identities, findings, is_third_party, is_binary_asset)

            # also scan UTF-16LE decoded text if file contains null bytes and is not a binary asset
            if b"\x00" in data and not is_binary_asset:
                utf16_ascii = b"\n".join(extract_strings(data, 4))
                scan_text_bytes(rel, utf16_ascii, identities, findings, is_third_party, False)

    scan_git_history(root, identities, findings)

    print(f"[privacy-source] scanned {files_scanned} files in {root.name}")
    print(f"[privacy-source] checks: user paths, AppData, emails, tokens/secrets, local-identity, PNG metadata, git history")
    if findings:
        print(f"[privacy-source] FAIL: {len(findings)} finding(s):")
        for f in findings:
            print(f"  - {f}")
        return 1
    print("[privacy-source] PASS: 0 findings")
    return 0


def scan_binaries(paths: list[pathlib.Path]) -> int:
    identities = runtime_identities()
    findings: list[str] = []

    for p in paths:
        if not p.is_file():
            findings.append(f"{p.name}: file does not exist")
            continue
        data = p.read_bytes()
        label = p.name
        seen_issues = set()

        def record(msg: str):
            if msg not in seen_issues:
                seen_issues.add(msg)
                findings.append(msg)

        for s in extract_strings(data, 4):
            low = s.lower()
            for ident in identities:
                if ident.encode("utf-8") in low:
                    record(f"{label}: contains local identity string")
            if RE_USER_PATH.search(s):
                record(f"{label}: contains user directory path ({s.decode('ascii', errors='replace')[:80]})")
            if RE_RUNNER_PATH.search(s):
                record(f"{label}: contains build runner path ({s.decode('ascii', errors='replace')[:80]})")
            if RE_APPDATA_PATH.search(s):
                record(f"{label}: contains AppData path ({s.decode('ascii', errors='replace')[:80]})")
            if RE_BINARY_PATH.search(s):
                record(f"{label}: contains source/PDB path ({s.decode('ascii', errors='replace')[:80]})")
            for m in RE_BINARY_EMAIL.finditer(s):
                addr = m.group(0).decode("ascii", errors="replace")
                record(f"{label}: contains email string ({addr})")
            for name, pat in RE_TOKENS:
                if pat.search(s):
                    record(f"{label}: matches {name}")

    print(f"[privacy-binary] scanned {len(paths)} binary file(s): {', '.join(p.name for p in paths)}")
    print(f"[privacy-binary] checks: ASCII+UTF16 strings for user, runner, AppData, source and PDB paths, emails, tokens, local-identity")
    if findings:
        print(f"[privacy-binary] FAIL: {len(findings)} finding(s):")
        for f in findings:
            print(f"  - {f}")
        return 1
    print("[privacy-binary] PASS: 0 findings")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Facet privacy and secret scanner")
    parser.add_argument("--source", type=pathlib.Path, help="Directory to scan as source export")
    parser.add_argument("--binary", nargs="+", type=pathlib.Path, help="Built binaries to scan")
    args = parser.parse_args()
    if not args.source and not args.binary:
        parser.error("specify --source and/or --binary")
    rc = 0
    if args.source:
        rc |= scan_source(args.source)
    if args.binary:
        rc |= scan_binaries(args.binary)
    sys.exit(rc)


if __name__ == "__main__":
    main()
