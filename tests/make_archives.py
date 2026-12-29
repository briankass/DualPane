# Makes the archives for archive_engine_test.cpp, with Python and 7-Zip.
import os, random, subprocess, sys, zipfile

out = os.path.abspath(sys.argv[1])
files = os.path.join(out, "files")
os.makedirs(os.path.join(files, "photos", "2024"), exist_ok=True)
os.makedirs(os.path.join(files, "empty folder"), exist_ok=True)


def write(name, data):
    with open(os.path.join(files, name), "wb") as f:
        f.write(data)


noise = random.Random(1).randbytes(3_000_000)
write("readme.txt", b"hello\r\n" * 1000)
write("nothing.txt", b"")
write(os.path.join("photos", "beach.bin"), noise)
write(os.path.join("photos", "2024", "Zürich 日本.txt"), "grüezi".encode())


def seven(*args):
    subprocess.run(["7z", *args], cwd=files, check=True, stdout=subprocess.DEVNULL)


seven("a", "../plain.zip", ".")
seven("a", "../plain.7z", ".")
seven("a", "-ms=on", "../solid.7z", ".")
seven("a", "../plain.tar", ".")
for kind, end in (("gzip", "gz"), ("bzip2", "bz2"), ("xz", "xz")):
    seven("a", "-t" + kind, "../plain.tar." + end, "../plain.tar")
seven("a", "-tgzip", "../readme.txt.gz", "readme.txt")
seven("a", "-psecret", "../locked.zip", ".")
seven("a", "-psecret", "-mem=AES256", "../aes.zip", ".")
seven("a", "-psecret", "../locked.7z", ".")
seven("a", "-psecret", "-mhe=on", "../hidden.7z", ".")
seven("a", "-v1m", "../pieces.7z", ".")

with zipfile.ZipFile(os.path.join(out, "evil.zip"), "w") as z:
    for name in ("../outside.txt", "..\\outside2.txt", "/abs.txt",
                 "C:/drive.txt", "a/../../../up.txt", "nul.txt",
                 "stream.txt:hidden", "dots./x.txt"):
        z.writestr(name, name)
    link = zipfile.ZipInfo("link")
    link.create_system = 3
    link.external_attr = 0o120777 << 16
    z.writestr(link, "C:/Windows")
    z.writestr("link/through.txt", "no")

with open(os.path.join(out, "plain.7z"), "rb") as f:
    data = f.read()
with open(os.path.join(out, "cut.7z"), "wb") as f:
    f.write(data[: len(data) // 2])
with open(os.path.join(out, "plain.zip"), "rb") as f:
    data = bytearray(f.read())
at = data.find(noise[1000:1100])  # Stored, as it can't be made smaller
at = at if at > 0 else len(data) // 2
data[at + 50] ^= 0xFF
with open(os.path.join(out, "broken.zip"), "wb") as f:
    f.write(data)
with open(os.path.join(out, "text.zip"), "wb") as f:
    f.write(b"this is no archive" * 100)
