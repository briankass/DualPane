#include "pdf_engine.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <set>
#include <stdexcept>

#include <qpdf/Buffer.hh>
#include <qpdf/Pl_Discard.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFExc.hh>
#include <qpdf/QPDFJob.hh>
#include <qpdf/QPDFLogger.hh>
#include <qpdf/QPDFOutlineDocumentHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFSystemError.hh>
#include <qpdf/QPDFWriter.hh>
#include <qpdf/QUtil.hh>

namespace pdf {
namespace {

struct Stopped : std::runtime_error {
    Stopped() : std::runtime_error("stopped") {}
};

std::shared_ptr<QPDFLogger> Quiet() {
    auto logger = QPDFLogger::create();
    auto nowhere = std::make_shared<Pl_Discard>();
    logger->setInfo(nowhere);
    logger->setWarn(nowhere);
    logger->setError(nowhere);
    return logger;
}

// What went wrong, for the exception that's being handled.
Status Problem(bool writing) {
    try {
        throw;
    } catch (const Stopped&) {
        return Status::Cancelled;
    } catch (const QPDFExc& e) {
        switch (e.getErrorCode()) {
            case qpdf_e_password:
                return Status::NeedPassword;
            case qpdf_e_damaged_pdf:
            case qpdf_e_pages:
            case qpdf_e_object:
            case qpdf_e_unsupported:
                return Status::Damaged;
            default:
                return Status::Failed;
        }
    } catch (const QPDFSystemError& e) {
        return e.getErrno() == ENOSPC ? Status::DiskFull
               : writing              ? Status::CantWrite
                                      : Status::CantRead;
    } catch (const std::exception&) {
        return Status::Failed;
    }
}

void Load(QPDF& file, const std::string& path, const std::string& password) {
    file.setLogger(Quiet());
    file.setSuppressWarnings(true);
    // Older PDFs have passwords in other alphabets than UTF-8.
    std::vector<std::string> ways = {password};
    for (const std::string& way : QUtil::possible_repaired_encodings(password)) {
        if (way != password) {
            ways.push_back(way);
        }
    }
    for (size_t i = 0; i < ways.size(); i++) {
        try {
            file.processFile(path.c_str(), ways[i].c_str());
            return;
        } catch (const QPDFExc& e) {
            if (e.getErrorCode() != qpdf_e_password || i + 1 == ways.size()) {
                throw;
            }
        }
    }
}

Size SizeOf(QPDFPageObjectHelper page) {
    Size size{612, 792};
    QPDFObjectHandle box = page.getCropBox();
    if (box.isRectangle()) {
        auto r = box.getArrayAsRectangle();
        double width = std::abs(r.urx - r.llx);
        double height = std::abs(r.ury - r.lly);
        if (width >= 1 && height >= 1) {
            size = {width, height};
        }
    }
    QPDFObjectHandle turn = page.getAttribute("/Rotate", false);
    if (turn.isInteger() && turn.getIntValue() / 90 % 2 != 0) {
        std::swap(size.width, size.height);
    }
    return size;
}

// Takes out the bookmarks of pages that aren't there anymore.
class Bookmarks {
   public:
    explicit Bookmarks(QPDF& file) {
        for (auto& page : QPDFPageDocumentHelper(file).getAllPages()) {
            pages_.insert(page.getObjectHandle().getObjGen());
        }
        QPDFObjectHandle root = file.getRoot().getKey("/Outlines");
        if (!root.isDictionary()) {
            return;
        }
        QPDFOutlineDocumentHelper helper(file);
        bool any = false;
        for (auto& top : helper.getTopLevelOutlines()) {
            any |= Look(top);
        }
        if (!any) {
            file.getRoot().removeKey("/Outlines");
        } else if (!gone_.empty()) {
            Link(root, helper.getTopLevelOutlines());
        }
    }

   private:
    // Whether it stays.
    bool Look(QPDFOutlineObjectHelper& item) {
        bool any = false;
        for (auto& kid : item.getKids()) {
            any |= Look(kid);
        }
        QPDFObjectHandle object = item.getObjectHandle();
        QPDFObjectHandle page = item.getDestPage();
        // Bookmarks can also open a web page, or just be a heading.
        bool points = object.hasKey("/Dest") ||
                      (object.getKey("/A").isDictionary() &&
                       object.getKey("/A").getKey("/S").isNameAndEquals("/GoTo"));
        bool there = page.isIndirect() && pages_.count(page.getObjGen()) != 0;
        if (!any && (points ? !there : !item.getKids().empty())) {
            gone_.insert(object.getObjGen());
            return false;
        }
        if (points && !there) {
            object.removeKey("/Dest");  // A heading for those below it
            object.removeKey("/A");
        }
        return true;
    }

    // How many are open below it.
    int Link(QPDFObjectHandle parent, std::vector<QPDFOutlineObjectHelper> kids) {
        std::erase_if(kids, [&](QPDFOutlineObjectHelper& kid) {
            return gone_.count(kid.getObjectHandle().getObjGen()) != 0;
        });
        for (const char* key : {"/First", "/Last"}) {
            parent.removeKey(key);
        }
        int open = 0;
        for (size_t i = 0; i < kids.size(); i++) {
            QPDFObjectHandle kid = kids[i].getObjectHandle();
            kid.removeKey("/Prev");
            kid.removeKey("/Next");
            if (i > 0) {
                kid.replaceKey("/Prev", kids[i - 1].getObjectHandle());
            }
            if (i + 1 < kids.size()) {
                kid.replaceKey("/Next", kids[i + 1].getObjectHandle());
            }
            QPDFObjectHandle count = kid.getKey("/Count");
            bool closed = count.isInteger() && count.getIntValue() < 0;
            int below = Link(kid, kids[i].getKids());
            kid.removeKey("/Count");
            if (below) {
                kid.replaceKey("/Count",
                               QPDFObjectHandle::newInteger(closed ? -below : below));
            }
            open += 1 + (closed ? 0 : below);
        }
        if (!kids.empty()) {
            parent.replaceKey("/First", kids.front().getObjectHandle());
            parent.replaceKey("/Last", kids.back().getObjectHandle());
            parent.replaceKey("/Count", QPDFObjectHandle::newInteger(open));
        }
        return open;
    }

    std::set<QPDFObjGen> pages_;
    std::set<QPDFObjGen> gone_;
};

void Remove(const std::string& path) {
    try {
        QUtil::remove_file(path.c_str());
    } catch (const std::exception&) {
    }
}

// "1-4,7" for pages counted from 0.
std::string Ranges(const std::vector<int>& pages) {
    std::string text;
    for (size_t i = 0; i < pages.size();) {
        size_t last = i;
        while (last + 1 < pages.size() && pages[last + 1] == pages[last] + 1) {
            last++;
        }
        text += (text.empty() ? "" : ",") + std::to_string(pages[i] + 1);
        if (last > i) {
            text += "-" + std::to_string(pages[last] + 1);
        }
        i = last + 1;
    }
    return text;
}

}  // namespace

Status Open(const std::string& path, const std::string& password, Info& info) {
    info = {};
    try {
        QPDF file;
        Load(file, path, password);
        for (auto& page : QPDFPageDocumentHelper(file).getAllPages()) {
            info.pages.push_back(SizeOf(page));
        }
        info.encrypted = file.isEncrypted();
        QPDFObjectHandle form = file.getRoot().getKey("/AcroForm");
        if (form.isDictionary() && form.getKey("/SigFlags").isInteger()) {
            info.isSigned = (form.getKey("/SigFlags").getIntValue() & 1) != 0;
        }
        return info.pages.empty() ? Status::Damaged : Status::Ok;
    } catch (...) {
        Status status = Problem(false);
        return status == Status::Failed ? Status::Damaged : status;
    }
}

Status Unlock(const std::string& path, const std::string& password,
              std::string& bytes) {
    bytes.clear();
    try {
        QPDF file;
        Load(file, path, password);
        QPDFWriter writer(file);
        writer.setOutputMemory();
        writer.setPreserveEncryption(false);
        writer.setStaticID(true);
        writer.write();
        std::shared_ptr<Buffer> made = writer.getBufferSharedPointer();
        bytes.assign(reinterpret_cast<const char*>(made->getBuffer()),
                     made->getSize());
        return Status::Ok;
    } catch (...) {
        return Problem(false);
    }
}

Status Save(const std::vector<Source>& sources,
            const std::vector<Page>& pages,
            int main,
            const std::string& to,
            const Progress& progress) {
    if (pages.empty()) {
        return Status::Failed;
    }
    bool writing = false;
    try {
        std::vector<std::string> words = {"qpdf"};
        const Source* locked = nullptr;
        for (const Page& page : pages) {
            const Source& source = sources.at(page.source);
            if (!locked && source.encrypted) {
                locked = &source;
            }
        }
        if (main >= 0) {
            const Source& source = sources.at(static_cast<size_t>(main));
            words.push_back(source.path);
            if (!source.password.empty()) {
                words.push_back("--password=" + source.password);
            }
            if (source.encrypted) {
                locked = nullptr;  // Keeps its own
            }
        } else {
            words.push_back("--empty");
        }
        if (locked) {
            words.push_back("--copy-encryption=" + locked->path);
            if (!locked->password.empty()) {
                words.push_back("--encryption-file-password=" + locked->password);
            }
        }
        words.push_back("--pages");
        for (size_t i = 0; i < pages.size();) {
            std::vector<int> some;
            size_t source = pages[i].source;
            for (; i < pages.size() && pages[i].source == source; i++) {
                some.push_back(pages[i].page);
            }
            words.push_back(sources.at(source).path);
            if (!sources[source].password.empty()) {
                words.push_back("--password=" + sources[source].password);
            }
            words.push_back(Ranges(some));
        }
        words.push_back("--");
        for (int turn : {90, 180, 270}) {
            std::vector<int> some;
            for (size_t i = 0; i < pages.size(); i++) {
                if (pages[i].turn == turn) {
                    some.push_back(static_cast<int>(i));
                }
            }
            if (!some.empty()) {
                words.push_back("--rotate=+" + std::to_string(turn) + ":" +
                                Ranges(some));
            }
        }
        words.push_back("--progress");
        words.push_back("--no-warn");
        words.push_back("--warning-exit-0");
        words.push_back(to);

        std::vector<const char*> arguments;
        for (const std::string& word : words) {
            arguments.push_back(word.c_str());
        }
        arguments.push_back(nullptr);
        auto tell = [&progress](int percent) {
            if (progress && !progress(percent)) {
                throw Stopped();
            }
        };
        QPDFJob job;
        job.setLogger(Quiet());
        job.registerProgressReporter(tell);
        job.initializeFromArgv(arguments.data());
        tell(0);
        std::unique_ptr<QPDF> file = job.createQPDF();
        if (!file) {
            return Status::Failed;
        }
        tell(0);
        if (main >= 0) {
            Bookmarks tidy(*file);
        }
        writing = true;
        job.writeQPDF(*file);
        return Status::Ok;
    } catch (...) {
        Status status = Problem(writing);
        if (writing) {
            Remove(to);
        }
        return status;
    }
}

bool TakeJpeg(const std::string& file, Picture& picture) {
    auto byte = [&file](size_t at) {
        return static_cast<unsigned char>(file[at]);
    };
    if (file.size() < 4 || byte(0) != 0xFF || byte(1) != 0xD8) {
        return false;
    }
    std::string kept = file.substr(0, 2);
    bool sized = false;
    for (size_t at = 2; at + 4 <= file.size();) {
        if (byte(at) != 0xFF) {
            return false;
        }
        int kind = byte(at + 1);
        if (kind == 0xFF) {  // Padding
            at++;
            continue;
        }
        size_t length = byte(at + 2) * 256u + byte(at + 3);
        if (length < 2 || at + 2 + length > file.size()) {
            return false;
        }
        if (kind == 0xDA) {  // The picture itself
            if (!sized) {
                return false;
            }
            kept.append(file, at, std::string::npos);
            picture.data = std::move(kept);
            picture.jpeg = true;
            return true;
        }
        bool frame = kind >= 0xC0 && kind <= 0xCF && kind != 0xC4 &&
                     kind != 0xC8 && kind != 0xCC;
        if (frame) {
            if ((kind != 0xC0 && kind != 0xC1 && kind != 0xC2) || length < 8 ||
                byte(at + 4) != 8) {
                return false;  // Kinds that PDF readers can't show
            }
            picture.height = byte(at + 5) * 256 + byte(at + 6);
            picture.width = byte(at + 7) * 256 + byte(at + 8);
            picture.colors = byte(at + 9);
            if (!picture.width || !picture.height ||
                (picture.colors != 1 && picture.colors != 3)) {
                return false;
            }
            sized = true;
        }
        // Of the notes programs add, only Adobe's says something about colors.
        bool note = (kind >= 0xE0 && kind <= 0xEF && kind != 0xEE) || kind == 0xFE;
        if (!note) {
            kept.append(file, at, 2 + length);
        }
        at += 2 + length;
    }
    return false;
}

Status MakePicturePage(const Picture& picture, const std::string& to) {
    bool writing = false;
    try {
        bool lies = picture.orientation >= 5 && picture.orientation <= 8;
        double across = lies ? picture.height : picture.width;
        double down = lies ? picture.width : picture.height;
        if (across < 1 || down < 1) {
            return Status::Failed;
        }
        // As wide as a sheet of paper, or smaller if there's little to see.
        double width = std::min(across > down ? 792.0 : 612.0, across * 0.75);
        double height = width * down / across;
        double most = 14400;  // What a PDF can have
        if (height > most) {
            width *= most / height;
            height = most;
        }
        width = std::max(width, 3.0);
        height = std::max(height, 3.0);

        QPDF file;
        file.setLogger(Quiet());
        file.emptyPDF();
        QPDFObjectHandle image = file.newStream(picture.data);
        QPDFObjectHandle about = image.getDict();
        about.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
        about.replaceKey("/Subtype", QPDFObjectHandle::newName("/Image"));
        about.replaceKey("/Width", QPDFObjectHandle::newInteger(picture.width));
        about.replaceKey("/Height", QPDFObjectHandle::newInteger(picture.height));
        about.replaceKey("/BitsPerComponent", QPDFObjectHandle::newInteger(8));
        about.replaceKey("/ColorSpace",
                         QPDFObjectHandle::newName(picture.colors == 1
                                                       ? "/DeviceGray"
                                                       : "/DeviceRGB"));
        if (picture.jpeg) {
            about.replaceKey("/Filter", QPDFObjectHandle::newName("/DCTDecode"));
        }
        // Where the picture's right and up go, and its corner.
        static const int kTurns[8][6] = {
            {1, 0, 0, 1, 0, 0},  {-1, 0, 0, 1, 1, 0}, {-1, 0, 0, -1, 1, 1},
            {1, 0, 0, -1, 0, 1}, {0, -1, -1, 0, 1, 1}, {0, -1, 1, 0, 0, 1},
            {0, 1, 1, 0, 0, 0},  {0, 1, -1, 0, 1, 0}};
        const int* turn = kTurns[std::clamp(picture.orientation, 1, 8) - 1];
        std::string content = "q ";
        for (int i = 0; i < 6; i++) {
            content +=
                QUtil::double_to_string(turn[i] * (i % 2 ? height : width), 4) + " ";
        }
        content += "cm /Im0 Do Q\n";
        QPDFObjectHandle page = file.makeIndirectObject(QPDFObjectHandle::parse(
            "<< /Type /Page /Resources << /XObject << >> >> >>"));
        page.replaceKey("/MediaBox", QPDFObjectHandle::newArray(
                                         QPDFObjectHandle::Rectangle(0, 0, width,
                                                                     height)));
        page.getKey("/Resources").getKey("/XObject").replaceKey("/Im0", image);
        page.replaceKey("/Contents", file.newStream(content));
        QPDFPageDocumentHelper(file).addPage(page, false);
        writing = true;
        QPDFWriter writer(file, to.c_str());
        writer.write();
        return Status::Ok;
    } catch (...) {
        Status status = Problem(writing);
        if (writing) {
            Remove(to);
        }
        return status;
    }
}

}  // namespace pdf
