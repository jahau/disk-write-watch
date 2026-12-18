#pragma once

#include <cstddef>
#include <stdexcept>
#include <vector>

namespace dww {

// Fixed-capacity FIFO. Pushing into a full buffer overwrites the oldest element, so memory use
// never grows past the capacity chosen at construction, however long a session runs.
template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(std::size_t capacity = 0) : capacity_(capacity) {}

    std::size_t capacity() const { return capacity_; }
    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }

    void push(const T& value) {
        if (capacity_ == 0) return;
        if (data_.size() < capacity_) {
            data_.push_back(value);
            ++size_;
            return;
        }
        data_[head_] = value;
        head_ = (head_ + 1) % capacity_;
    }

    // Element i, counted from the oldest (0) to the newest (size() - 1).
    const T& operator[](std::size_t i) const { return data_[(head_ + i) % data_.size()]; }

    const T& at(std::size_t i) const {
        if (i >= size_) throw std::out_of_range("RingBuffer::at");
        return (*this)[i];
    }

    const T& front() const { return (*this)[0]; }
    const T& back() const { return (*this)[size_ - 1]; }

    void clear() {
        data_.clear();
        head_ = 0;
        size_ = 0;
    }

    // Changes the capacity and keeps the newest elements that still fit.
    void set_capacity(std::size_t capacity) {
        std::vector<T> kept;
        const std::size_t keep = size_ < capacity ? size_ : capacity;
        kept.reserve(keep);
        for (std::size_t i = size_ - keep; i < size_; ++i) kept.push_back((*this)[i]);
        data_ = std::move(kept);
        capacity_ = capacity;
        head_ = 0;
        size_ = keep;
    }

private:
    std::vector<T> data_;
    std::size_t capacity_ = 0;
    std::size_t head_ = 0;  // index of the oldest element once the buffer is full
    std::size_t size_ = 0;
};

}  // namespace dww
