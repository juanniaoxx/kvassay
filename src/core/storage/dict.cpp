#include "kvcore/storage/dict.hpp"

namespace kvcore {

// P0/P1 之前 buckets_ 一直是空的，所以这里什么都不释放。
// TODO(P1): 实现 free_all()（遍历两个表、删链、释放 Node），析构里调用它。
Dict::~Dict() {}

// TODO(P1): set / get / erase / sample_keys / rehash_step / scan

}  // namespace kvcore
