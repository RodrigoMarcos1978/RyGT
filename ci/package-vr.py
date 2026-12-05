"""Build the VR distribution from the December 3 package and locally built VR binaries."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import zipfile


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def checked_archive(path, expected):
    if sha256(path.read_bytes()) != expected:
        raise ValueError(f"Unexpected checksum for {path.name}")
    return zipfile.ZipFile(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("official_zip", "openxr_windows_zip", "launcher", "renderer", "output_zip"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    commit = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=Path(__file__).resolve().parents[1], text=True
    ).strip()
    replacements = {
        "RyGTLauncher.exe": args.launcher.read_bytes(),
        "libs/libSceVideoOut.prx": args.renderer.read_bytes(),
    }
    with checked_archive(args.openxr_windows_zip, "800ec772e2f9448a26ab9f579f4914d984346dd9d0d7c007841abe21d2c8ff2f") as xr:
        replacements["openxr_loader.dll"] = xr.read("x64/bin/openxr_loader.dll")
        replacements["licenses/OpenXR/LICENSE"] = xr.read("share/doc/openxr/LICENSE")
    with checked_archive(args.official_zip, "1cc612b820f50622f8d8cc9b65b6a38726fdfb82f977885f7fcc6acc67025ea8") as original:
        files = {n.split("/", 1)[1]: n for n in original.namelist() if not n.endswith("/")}
        info = json.loads(original.read(files["BUILD_INFO.txt"]))
        info["upstream_commit"] = info["commit"]
        info["upstream_pipeline"] = info.pop("pipeline")
        info.update(commit=commit, channel="vr", renderer_source=f"https://github.com/RodrigoMarcos1978/RyGT.git\n{commit}\n",
                    launcher_sha256=sha256(replacements["RyGTLauncher.exe"]),
                    renderer_sha256=sha256(replacements["libs/libSceVideoOut.prx"]),
                    openxr_loader_version="1.1.62")
        replacements["BUILD_INFO.txt"] = (json.dumps(info, indent=2) + "\n").encode()
        prefix = args.output_zip.stem + "/"
        checksums = []
        with zipfile.ZipFile(args.output_zip, "x", compression=zipfile.ZIP_DEFLATED) as output:
            for name in sorted((files.keys() | replacements.keys()) - {"SHA256SUMS.txt"}):
                data = replacements[name] if name in replacements else original.read(files[name])
                output.writestr(prefix + name, data)
                checksums.append(f"{sha256(data)}  {name}\n")
            output.writestr(prefix + "SHA256SUMS.txt", "".join(checksums))
    args.output_zip.with_suffix(".zip.sha256").write_text(
        f"{sha256(args.output_zip.read_bytes())}  {args.output_zip.name}\n", encoding="ascii"
    )


if __name__ == "__main__":
    main()
