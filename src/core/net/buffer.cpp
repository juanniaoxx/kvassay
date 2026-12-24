#include "kvcore/net/buffer.hpp"

namespace kvcore::net {

void InputBuffer::append(std::string_view bytes) { buf_.append(bytes); }

void InputBuffer::consume(std::size_t bytes) noexcept {
  if (bytes >= readable_bytes()) {
    buf_.clear();
    read_pos_ = 0;
    return;
  }
  read_pos_ += bytes;
  // Reclaim the consumed prefix in batches instead of moving the tail on
  // every parsed command.
  if (read_pos_ >= 4096 && read_pos_ * 2 >= buf_.size()) {
    buf_.erase(0, read_pos_);
    read_pos_ = 0;
  }
}

}  // namespace kvcore::net
