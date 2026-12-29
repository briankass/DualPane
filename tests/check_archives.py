# Checks the archives archive_engine_test.cpp made with other programs: 7-Zip,
# Python and Windows' own ZIP folders.
import os, subprocess, sys, zipfile

made = os.path.abspath(sys.argv[1])
names = {"Trip/", "Trip/empty/", "Trip/beach.bin", "Trip/nothing.txt",
         "Trip/Zürich 日本.txt", "list.txt", "list (2).txt"}
failures = 0


def check(ok, what):
    global failures
    print("ok:" if ok else "FAILED:", what)
    failures += not ok


for name, password in (("new.zip", ""), ("new.7z", ""),
                       ("new-locked.zip", "secret 1"),
                       ("new-locked.7z", "pässword"),
                       ("part.zip", ""), ("part.7z", ""), ("deep.7z", "")):
    result = subprocess.run(["7z", "t", "-p" + password,
                             os.path.join(made, name)], capture_output=True)
    check(result.returncode == 0, f"7-Zip reads {name}")

with zipfile.ZipFile(os.path.join(made, "new.zip")) as archive:
    check(set(archive.namelist()) == names and archive.testzip() is None,
          "Python reads new.zip")
with zipfile.ZipFile(os.path.join(made, "new-locked.zip")) as archive:
    files = [item for item in archive.infolist() if not item.is_dir()]
    # 99 is AES. The empty file has nothing to protect.
    check(all(item.compress_type == 99 for item in files if item.file_size),
          "new-locked.zip uses AES")

script = ("$z=(New-Object -ComObject Shell.Application).Namespace('%s');"
          "$z.Items().Count; $z.ParseName('Trip').GetFolder.Items().Count"
          % os.path.join(made, "new.zip"))
result = subprocess.run(["powershell", "-NoProfile", "-Command", script],
                        capture_output=True, text=True)
check(result.stdout.split() == ["3", "4"], "Windows opens new.zip " +
      repr(result.stdout + result.stderr))

print("all tests passed" if not failures else f"{failures} tests FAILED")
sys.exit(failures != 0)
