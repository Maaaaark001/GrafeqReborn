"""Build a delay-load import library for a DLL.

gendef writes to stdout only, and CMake custom commands cannot redirect, so
this wrapper captures the definition file and then hands it to dlltool.
"""
import subprocess, sys

def main():
    if len(sys.argv) != 6:
        sys.exit("usage: gen_delaylib.py <gendef> <dlltool> <dll> <def> <out.a>")
    gendef, dlltool, dll, def_path, out_a = sys.argv[1:6]
    with open(def_path, "wb") as f:
        f.write(subprocess.check_output([gendef, dll]))
    subprocess.check_call([dlltool, "-d", def_path, "-D", dll.split("/")[-1].split("\\")[-1],
                           "--output-delaylib", out_a])

if __name__ == "__main__":
    main()