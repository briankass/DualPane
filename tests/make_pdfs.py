"""Makes the PDFs for pdf_engine_test. Usage: make_pdfs.py folder"""
import io
import os
import sys

from PIL import Image
from pypdf import PdfWriter
from pypdf.generic import (ArrayObject, DecodedStreamObject, DictionaryObject,
                           NameObject, NumberObject, TextStringObject)

folder = sys.argv[1]
os.makedirs(folder, exist_ok=True)


def writer(name, count, width=612, height=792):
    pdf = PdfWriter()
    font = pdf._add_object(DictionaryObject({
        NameObject("/Type"): NameObject("/Font"),
        NameObject("/Subtype"): NameObject("/Type1"),
        NameObject("/BaseFont"): NameObject("/Helvetica")}))
    for i in range(1, count + 1):
        page = pdf.add_blank_page(width, height)
        stream = DecodedStreamObject()
        stream.set_data(f"BT /F1 40 Tf 72 600 Td ({name} {i}) Tj ET".encode())
        page[NameObject("/Contents")] = pdf._add_object(stream)
        page[NameObject("/Resources")] = DictionaryObject({
            NameObject("/Font"): DictionaryObject({NameObject("/F1"): font})})
    return pdf


def save(pdf, name):
    with open(os.path.join(folder, name), "wb") as file:
        pdf.write(file)


guide = writer("guide", 6)
guide.add_metadata({"/Title": "The guide"})
first = guide.add_outline_item("Start", 0)
guide.add_outline_item("Second", 1, parent=first)
days = guide.add_outline_item("Days", 2)
guide.add_outline_item("Day two", 3, parent=days)
guide.add_outline_item("End", 5)
guide.pages[4].rotate(90)
save(guide, "guide.pdf")
# A name with letters of its own, and with what qpdf's command line has a
# meaning for.
save(writer("plan", 2, 792, 612), "pl\u00e4n @ 1-z \u65e5.pdf")

locked = writer("locked", 3)
locked.encrypt("s\u00e9cret", "owner", algorithm="AES-256")
save(locked, "locked.pdf")
old = writer("old", 2)
old.encrypt("old", "owner", algorithm="RC4-128")
save(old, "old.pdf")
rules = writer("rules", 2)
rules.encrypt("", "owner", algorithm="AES-128")
save(rules, "rules.pdf")

form = writer("form", 2)
field = form._add_object(DictionaryObject({
    NameObject("/Type"): NameObject("/Annot"),
    NameObject("/Subtype"): NameObject("/Widget"),
    NameObject("/FT"): NameObject("/Tx"),
    NameObject("/T"): TextStringObject("name"),
    NameObject("/V"): TextStringObject("Sam"),
    NameObject("/Rect"): ArrayObject([NumberObject(n) for n in (72, 500, 300, 530)]),
    NameObject("/P"): form.pages[1].indirect_reference}))
form.pages[1][NameObject("/Annots")] = ArrayObject([field])
form._root_object[NameObject("/AcroForm")] = form._add_object(DictionaryObject({
    NameObject("/Fields"): ArrayObject([field]),
    NameObject("/SigFlags"): NumberObject(3)}))
save(form, "form.pdf")

with open(os.path.join(folder, "guide.pdf"), "rb") as file:
    data = file.read()
with open(os.path.join(folder, "cut.pdf"), "wb") as file:
    file.write(data[:-300])  # Without the table at its end
with open(os.path.join(folder, "not.pdf"), "wb") as file:
    file.write(b"This is only text.\n" * 20)
with open(os.path.join(folder, "empty.pdf"), "wb"):
    pass

# The top left is red, the top right green, the bottom blue.
for orientation in range(1, 9):
    picture = Image.new("RGB", (400, 200), (0, 0, 255))
    picture.paste((255, 0, 0), (0, 0, 200, 100))
    picture.paste((0, 255, 0), (200, 0, 400, 100))
    exif = Image.Exif()
    exif[0x0112] = orientation
    exif[0x010F] = "SecretCamera"
    picture.save(os.path.join(folder, f"photo{orientation}.jpg"), quality=95,
                 exif=exif)
Image.new("L", (30, 40), 128).save(os.path.join(folder, "gray.jpg"))
Image.new("CMYK", (30, 40)).save(os.path.join(folder, "cmyk.jpg"))
Image.new("RGB", (300, 300), (10, 200, 90)).save(
    os.path.join(folder, "progressive.jpg"), progressive=True)
