"""Looks at the PDFs pdf_engine_test made. Usage: check_pdfs.py folder"""
import io
import os
import sys

from PIL import Image
from pypdf import PdfReader

folder = sys.argv[1]
failures = 0


def check(ok, what):
    global failures
    if not ok:
        failures += 1
        print("FAILED:", what)


def read(name, password=None):
    reader = PdfReader(os.path.join(folder, name), strict=True)
    if password is not None:
        check(reader.is_encrypted, name + " is protected")
        check(reader.decrypt(password) != 0, name + " opens with the password")
    else:
        check(not reader.is_encrypted, name + " isn't protected")
    return reader


def texts(reader):
    return [page.extract_text().strip() for page in reader.pages]


def turns(reader):
    return [page.rotation % 360 for page in reader.pages]


def titles(items):
    return [titles(i) if isinstance(i, list) else i.title for i in items]


mixed = read("out_mixed.pdf")
check(texts(mixed) == ["plan 2", "guide 3", "guide 1", "plan 1", "form 2",
                       "guide 5"], "order of mixed: " + str(texts(mixed)))
check(turns(mixed) == [0, 90, 0, 180, 0, 180], "turns: " + str(turns(mixed)))
check(mixed.get_fields()["name"].value == "Sam", "form in mixed")
check(not mixed.outline, "no bookmarks")

edited = read("out_edited.pdf")
check(texts(edited) == ["guide 1", "guide 4", "guide 3", "guide 5"], "edited")
check(turns(edited) == [0, 270, 0, 90], "edited's turns")
check(edited.metadata.title == "The guide", "title")
check(titles(edited.outline) == ["Start", "Days", ["Day two"]],
      "bookmarks: " + str(titles(edited.outline)))
last = read("out_last.pdf")
check(titles(last.outline) == ["End"], "last bookmark")
with open(os.path.join(folder, "out_last.pdf"), "rb") as file:
    check(b"Day two" not in file.read(), "nothing left of the others")

check(texts(read("out_locked.pdf", "s\u00e9cret")) == ["locked 3", "locked 1"],
      "locked")
check(texts(read("out_locked2.pdf", "s\u00e9cret")) == ["guide 1", "locked 2"],
      "locked 2")
check(texts(read("out_locked3.pdf", "s\u00e9cret")) == ["locked 2"], "locked 3")
check(texts(read("out_old.pdf", "old")) == ["old 2", "guide 2"], "old")
check(texts(read("out_rules.pdf", "")) == ["rules 2"], "rules")
form = read("out_form.pdf")
check(texts(form) == ["form 2", "form 1"] and turns(form) == [90, 0], "form")
check(form.get_fields()["name"].value == "Sam", "form's field")

for i in range(1, 9):
    page = read(f"out_photo{i}.pdf").pages[0]
    box = page.mediabox
    check((box.width > box.height) == (i < 5), f"shape of photo {i}")
    check(abs(float(max(box.width, box.height) / min(box.width, box.height)) - 2)
          < 0.01, f"size of photo {i}")
check(read("out_gray.pdf").pages[0].images[0].image.size == (30, 40), "gray")
pictures = read("out_pictures.pdf")
check(len(pictures.pages) == 2 and turns(pictures) == [90, 0], "pictures")
check(pictures.pages[1].mediabox.height <= 14400, "not too tall")
image = pictures.pages[1].images[0].image
check(image.size == (100, 20000) and image.convert("RGB").getpixel((5, 9000))
      == (255, 128, 16), "pixels")

print(f"{failures} failed" if failures else "all checks passed")
sys.exit(failures != 0)
