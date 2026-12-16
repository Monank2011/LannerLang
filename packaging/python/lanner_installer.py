"""Install the latest Lanner compiler release from GitHub."""
from __future__ import annotations

import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

REPO = "Monank2011/LannerLang"

# Flags forwarded to the in-package installer (install.sh / install.ps1).
FORWARDABLE_FLAGS = ("-y", "--no-llvm", "--no-modify-path")


def github_headers() -> dict[str, str]:
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "lannerlang-installer"}
    token = os.environ.get("GITHUB_TOKEN")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    return headers


def download(url: str, destination: Path) -> None:
    request = urllib.request.Request(url, headers=github_headers())
    with urllib.request.urlopen(request) as response, destination.open("wb") as output:
        shutil.copyfileobj(response, output)


def release_version(tag: str) -> str:
    """Tag 'v4.0.0' (one optional leading 'v') -> '4.0.0'. Unlike lstrip, extra
    leading 'v' characters in the tag are kept."""
    return tag[1:] if tag.startswith("v") else tag


def extract_safely(archive: Path, destination: Path, is_zip: bool) -> None:
    """Extract an archive, refusing members that escape the destination directory."""
    destination = destination.resolve()
    if is_zip:
        with zipfile.ZipFile(archive) as package:
            for name in package.namelist():
                target = (destination / name).resolve()
                if target != destination and destination not in target.parents:
                    raise RuntimeError("release archive contains an unsafe path")
            package.extractall(destination)
        return
    with tarfile.open(archive, "r:gz") as package:
        for member in package.getmembers():
            target = (destination / member.name).resolve()
            if target != destination and destination not in target.parents:
                raise RuntimeError("release archive contains an unsafe path")
        package.extractall(destination)


def main() -> int:
    system = platform.system()
    machine = platform.machine().lower()
    if machine not in {"x86_64", "amd64"}:
        print("lanner-install currently supports x86_64 Linux and Windows.", file=sys.stderr)
        return 2
    platform_suffix = "linux-x86_64.tar.gz" if system == "Linux" else "windows-x86_64.zip"
    if system not in {"Linux", "Windows"}:
        print("lanner-install currently supports x86_64 Linux and Windows.", file=sys.stderr)
        return 2
    forwarded = [argument for argument in sys.argv[1:] if argument in FORWARDABLE_FLAGS]

    api_url = f"https://api.github.com/repos/{REPO}/releases/latest"
    request = urllib.request.Request(api_url, headers=github_headers())
    try:
        with urllib.request.urlopen(request) as response:
            release = json.load(response)
    except urllib.error.HTTPError as error:
        if error.code == 403:
            print("GitHub denied the release lookup (often an unauthenticated API rate limit). Set GITHUB_TOKEN and retry.", file=sys.stderr)
            return 1
        raise
    asset = next((item for item in release.get("assets", []) if item["name"].startswith("lanner-") and item["name"].endswith(platform_suffix)), None)
    if asset is None:
        print(f"Latest release has no {platform_suffix} compiler asset.", file=sys.stderr)
        return 1

    prefix = Path(os.environ.get("LANNER_PREFIX", Path.home() / ".local" / "lanner" / release_version(release["tag_name"])))
    with tempfile.TemporaryDirectory(prefix="lanner-install-") as temporary:
        archive = Path(temporary) / asset["name"]
        print(f"Downloading Lanner {release['tag_name']} from GitHub...")
        download(asset["browser_download_url"], archive)
        extract_safely(archive, Path(temporary), is_zip=(system == "Windows"))
        candidates = sorted(Path(temporary).glob("lanner-*-x86_64"))
        roots = [path for path in candidates if (path / "install.sh").exists() or (path / "install.ps1").exists()]
        if system == "Linux":
            if not roots or not (roots[0] / "install.sh").exists():
                print("The downloaded release archive has an unexpected layout (no install.sh).", file=sys.stderr)
                return 1
            subprocess.run(["bash", str(roots[0] / "install.sh"), *forwarded], check=True, env={**os.environ, "LANNER_PREFIX": str(prefix)})
        else:
            if not roots or not (roots[0] / "install.ps1").exists():
                print("The downloaded release archive has an unexpected layout (no install.ps1).", file=sys.stderr)
                return 1
            powershell = shutil.which("pwsh") or shutil.which("powershell")
            if not powershell:
                print("PowerShell is required to finish the Windows installation.", file=sys.stderr)
                return 2
            # Mirror the forwarded flags on the PowerShell installer's switches.
            ps_flags = ["-Yes"] if "-y" in forwarded else []
            if "--no-llvm" in forwarded:
                ps_flags.append("-NoLlvm")
            if "--no-modify-path" in forwarded:
                ps_flags.append("-NoModifyPath")
            subprocess.run([powershell, "-ExecutionPolicy", "Bypass", "-File", str(roots[0] / "install.ps1"), *ps_flags], check=True, env={**os.environ, "LANNER_PREFIX": str(prefix)})
    print(f"Lanner installed under {prefix}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
