// Takes the place of qpdf's Pl_DCT.cc, see jpeglib.h.
#include <qpdf/Pl_DCT.hh>

#include <stdexcept>

class Pl_DCT::Members {};

void Pl_DCT::setMemoryLimit(long) {}
void Pl_DCT::setScanLimit(int) {}
void Pl_DCT::setThrowOnCorruptData(bool) {}

std::unique_ptr<Pl_DCT::CompressConfig> Pl_DCT::make_compress_config(
    std::function<void(jpeg_compress_struct*)>) {
    return nullptr;
}

Pl_DCT::Pl_DCT(char const* identifier, Pipeline* next) :
    Pipeline(identifier, next) {}

Pl_DCT::Pl_DCT(char const* identifier, Pipeline* next, JDIMENSION, JDIMENSION,
               int, J_COLOR_SPACE, CompressConfig*) :
    Pipeline(identifier, next) {}

Pl_DCT::~Pl_DCT() = default;

void Pl_DCT::write(unsigned char const*, size_t) {
    throw std::runtime_error("JPEG pictures can't be opened");
}

void Pl_DCT::finish() {
    throw std::runtime_error("JPEG pictures can't be opened");
}
