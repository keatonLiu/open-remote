"""Writes version.json for the updater and the notes of this version's release, from CHANGELOG.md.

usage: release_notes.py <build number> <commit> <fallback text> <output folder>
"""
import datetime
import json
import pathlib
import re
import sys

REPO = "https://github.com/keatonLiu/open-remote"


def sections(text):
    """[(build, notes)], newest first"""
    parts = re.split(r"^## 1\.2\.(\d+)[^\n]*\n", text, flags=re.M)
    found = [(int(parts[i]), parts[i + 1].strip()) for i in range(1, len(parts), 2)]
    return sorted((s for s in found if s[1]), reverse=True)


def main():
    build, commit, fallback, out = int(sys.argv[1]), sys.argv[2], sys.argv[3], pathlib.Path(sys.argv[4])
    log = [s for s in sections(pathlib.Path("CHANGELOG.md").read_text(encoding="utf-8")) if s[0] <= build]
    if not log or log[0][0] != build:
        print(f"::warning::CHANGELOG.md has no section 1.2.{build}, using the commit message")
        log.insert(0, (build, "- " + fallback))
    assets = f"{REPO}/releases/download/v1.2.{build}"
    out.mkdir(parents=True, exist_ok=True)
    (out / "version.json").write_text(json.dumps({
        "version": f"1.2.{build}",
        "build": build,
        "commit": commit,
        "published_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "notes": log[0][1],
        "changelog": [{"build": b, "notes": n} for b, n in log[:30]],
        "windows_url": f"{REPO}/releases/download/latest/OpenRemote-Windows-x86_64.zip",  # for copies that were unpacked
        "windows_msi_url": f"{assets}/OpenRemote-Windows-x86_64.msi",
        "macos_url": f"{assets}/OpenRemote-macOS-arm64.dmg",
    }, ensure_ascii=False, indent=2), encoding="utf-8")
    (out / "notes.md").write_text(
        f"## 更新内容\n\n{log[0][1]}\n\n## 下载\n\n"
        f"- Windows：`OpenRemote-Windows-x86_64.msi`，双击安装，不需要管理员权限\n"
        f"- Mac（Apple 芯片）：`OpenRemote-macOS-arm64.dmg`\n\n已安装的程序会自动提示更新。\n", encoding="utf-8")


if __name__ == "__main__":
    main()
