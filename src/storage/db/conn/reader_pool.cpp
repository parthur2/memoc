// storage/db/conn/reader_pool.cpp —— Reader RAII 实现
#include "storage/db/conn/reader_pool.h"

#include "storage/db/db.h"

namespace agent::storage::db {

Reader::Reader(Reader&& o) noexcept : owner_(o.owner_), raw_(o.raw_) {
    o.owner_ = nullptr;
    o.raw_ = nullptr;
}

Reader& Reader::operator=(Reader&& o) noexcept {
    if (this != &o) {
        reset();
        owner_ = o.owner_;
        raw_ = o.raw_;
        o.owner_ = nullptr;
        o.raw_ = nullptr;
    }
    return *this;
}

Reader::~Reader() { reset(); }

void Reader::reset() {
    if (!raw_) return;
    if (owner_) owner_->releaseReaderImpl(owner_->impl_, raw_);
    owner_ = nullptr;
    raw_ = nullptr;
}

}  // namespace agent::storage::db