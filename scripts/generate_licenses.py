#!/usr/bin/env python3
import glob
import os
import sys

def main():
    print("Generating THIRD_PARTY_LICENSES.html...", file=sys.stderr)
    out_lines = [
        "<html><head><title>Third Party Licenses</title></head><body>",
        "<h1>Third Party Licenses</h1>"
    ]
    
    # Check vcpkg across potential install locations
    search_patterns = [
        "/build/vcpkg_installed/*/share/*/copyright",
        "build/vcpkg_installed/*/share/*/copyright",
        "vcpkg_installed/*/share/*/copyright",
        os.path.join(os.getcwd(), "build/vcpkg_installed/*/share/*/copyright"),
        os.path.join(os.getcwd(), "vcpkg_installed/*/share/*/copyright"),
        "/workspace/build/vcpkg_installed/*/share/*/copyright",
        "/workspace/vcpkg_installed/*/share/*/copyright",
        "/opt/vcpkg/installed/*/share/*/copyright",
        "/opt/vcpkg/packages/*/share/*/copyright",
    ]

    seen_packages = set()
    packages = []

    for pattern in search_patterns:
        for cp in glob.glob(pattern):
            pkg_name = os.path.basename(os.path.dirname(cp))
            if pkg_name in seen_packages:
                continue
            seen_packages.add(pkg_name)
            try:
                with open(cp, "r", encoding="utf-8", errors="replace") as f:
                    content = f.read()
                packages.append((pkg_name, content))
            except OSError as e:
                print(f"Warning: could not read {cp}: {e}", file=sys.stderr)
    
    packages.sort(key=lambda x: x[0])
    for name, content in packages:
        out_lines.append(f"<h2>{name}</h2>")
        out_lines.append(f"<pre>{content}</pre>")
        out_lines.append("<hr/>")
        
    out_lines.append("</body></html>")
    
    output_path = os.getenv("OUTPUT_PATH", "THIRD_PARTY_LICENSES.html")
    with open(output_path, "w", encoding="utf-8") as f:
        f.write("\n".join(out_lines))
    print(f"Generated {len(packages)} licenses.", file=sys.stderr)

if __name__ == "__main__":
    main()

