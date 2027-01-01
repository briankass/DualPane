// Opens PDFs and makes new ones from their pages, with qpdf's code. The rest of
// DualPane only sees this, so that qpdf's own headers stay in pdf_engine.cpp.
// Pages are copied as they are: text stays text, pictures aren't made again.
//
// Paths and passwords are UTF-8.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pdf {

enum class Status {
    Ok,
    Cancelled,
    NeedPassword,  // Or it's the wrong one
    CantRead,
    Damaged,  // Or not a PDF
    DiskFull,
    CantWrite,
    Failed,
};

struct Size {
    double width = 0;  // In points, the way the page is shown
    double height = 0;
};

struct Info {
    std::vector<Size> pages;
    bool encrypted = false;  // Also if it opens without a password
    bool isSigned = false;
};

Status Open(const std::string& path, const std::string& password, Info& info);

// The same PDF without its password, only in memory, for programs that can't
// read how it's locked or that it's damaged a little.
Status Unlock(const std::string& path, const std::string& password,
              std::string& bytes);

struct Source {
    std::string path;
    std::string password;
    bool encrypted = false;
};

struct Page {
    size_t source = 0;
    int page = 0;  // From 0
    int turn = 0;  // Clockwise: 0, 90, 180 or 270
};

// Hears how far it is, from 0 to 100; returning false stops it.
using Progress = std::function<bool(int percent)>;

// Writes the pages to a new file. What isn't on a page, such as the title and
// the bookmarks, comes from the source `main`; with -1, nothing does. If one of
// the sources has a password, so does the new file. Unless the result is Ok,
// nothing is left there.
Status Save(const std::vector<Source>& sources,
            const std::vector<Page>& pages,
            int main,
            const std::string& to,
            const Progress& progress);

struct Picture {
    int width = 0;  // Before it's turned
    int height = 0;
    int colors = 3;
    bool jpeg = false;
    int orientation = 1;  // As cameras write it, 1 to 8
    std::string data;     // A JPEG file, or rows of red, green and blue
};

// Takes a JPEG file that can go in a PDF as it is. False if it has to be made
// again first. Leaves out what the camera wrote, such as where it was taken.
bool TakeJpeg(const std::string& file, Picture& picture);

// Makes a PDF of one page that's just as large as the picture on it.
Status MakePicturePage(const Picture& picture, const std::string& to);

}  // namespace pdf
