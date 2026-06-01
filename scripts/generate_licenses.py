import os
import glob
import json

def main():
    print("Generating THIRD_PARTY_LICENSES.html...")
    out_lines = [
        "<html><head><title>Third Party Licenses</title></head><body>",
        "<h1>Third Party Licenses</h1>"
    ]
    
    # Check vcpkg
    vcpkg_packages = glob.glob("/opt/vcpkg/packages/*/share/*/copyright")
    packages = []
    for cp in vcpkg_packages:
        pkg_name = cp.split("/")[-3].split("_")[0]
        with open(cp, "r", encoding="utf-8", errors="replace") as f:
            content = f.read()
        packages.append((pkg_name, content))
    
    packages.sort()
    for name, content in packages:
        out_lines.append(f"<h2>{name}</h2>")
        out_lines.append(f"<pre>{content}</pre>")
        out_lines.append("<hr/>")
        
    out_lines.append("</body></html>")
    
    with open("THIRD_PARTY_LICENSES.html", "w") as f:
        f.write("\n".join(out_lines))
    print(f"Generated {len(packages)} licenses.")

if __name__ == "__main__":
    main()
