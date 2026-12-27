// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <type_traits>
#include "core/arm/fastinterp/fastinterp_types.h"

namespace Core::FastInterp {

// ============================================================================
// TLB-Style Block Cache
// ============================================================================
// Fixed-size, 4-way set-associative block cache (chosen over unordered_map for
// O(1) lookups with no per-entry allocation), with LRU replacement. The blocks
// themselves sit in one fixed-size store.

/// Number of sets in the cache (power of 2)
constexpr size_t CACHE_SETS = 16384;

/// Number of ways per set (associativity)
constexpr size_t CACHE_WAYS = 4;

/// Total number of cache entries. Busy scenes run more than 16384 different blocks, so a smaller
/// cache decodes the same code again in every frame.
constexpr size_t CACHE_SIZE = CACHE_SETS * CACHE_WAYS;

/// Room for the blocks. Most use far fewer than MAX_BLOCK_SIZE instructions, so each takes only the
/// space it needs.
constexpr size_t CACHE_STORE_BYTES = 12 * 1024 * 1024;

/// More guest bytes than a block can cover: its size in instructions times the largest inst_size
constexpr u64 MAX_BLOCK_BYTES = MAX_BLOCK_SIZE * 15;

/// Invalid tag marker (a guest PC of 0xFFFFFFFF can never be a real block start)
constexpr u32 INVALID_TAG = 0xFFFFFFFF;

static_assert(std::is_trivially_copyable_v<BasicBlock>);

/// Set-associative block cache with LRU replacement
class BlockCache {
public:
    /// Leaves the store alone, since Store writes a block before its first use. Writing to it here
    /// would take up its whole size for a core that never runs.
    BlockCache() {
        tags_.fill(INVALID_TAG);
        lru_state_.fill(0);
        free_.fill(NO_BLOCK);
    }

    /// Clear all cache entries
    void Clear() {
        for (size_t i = 0; i < CACHE_SIZE; ++i) {
            if (tags_[i] == INVALID_TAG) {
                continue; // Never used, or already reset by InvalidateRange
            }
            tags_[i] = INVALID_TAG;
            Disable(*blocks_[i]);
        }
        lru_state_.fill(0);
        free_.fill(NO_BLOCK);
        used_ = 0;
    }

    /// Invalidate cache entries whose decoded range intersects [start_addr, start_addr+length)
    void InvalidateRange(u32 start_addr, u32 length) {
        if (used_ == 0) {
            return; // Nothing cached, as in a core that never runs
        }
        const u64 end_addr = std::min<u64>(static_cast<u64>(start_addr) + length, INVALID_TAG);
        const u64 first_pc = start_addr - std::min<u64>(start_addr, MAX_BLOCK_BYTES);
        if (end_addr - first_pc < CACHE_SETS) {
            // Loading a code module does this for each address it patches, so look up the few
            // places where an affected block can start instead of walking the whole table
            for (u64 pc = first_pc; pc < end_addr; ++pc) {
                const u32 base = GetSetIndex(static_cast<u32>(pc)) * CACHE_WAYS;
                for (u32 way = 0; way < CACHE_WAYS; ++way) {
                    if (tags_[base + way] == pc) {
                        InvalidateIfAfter(base + way, start_addr);
                    }
                }
            }
            return;
        }
        for (size_t i = 0; i < CACHE_SIZE; ++i) {
            if (tags_[i] >= first_pc && tags_[i] < end_addr) {
                InvalidateIfAfter(i, start_addr);
            }
        }
    }

    /// Look up a block by PC
    BasicBlock* Lookup(u32 pc) {
        if (pc == INVALID_TAG) {
            return nullptr; // Would match an empty entry
        }
        u32 set_idx = GetSetIndex(pc);
        u32 base = set_idx * CACHE_WAYS;

        for (u32 way = 0; way < CACHE_WAYS; ++way) {
            if (tags_[base + way] == pc) {
                UpdateLRU(set_idx, way);
                return blocks_[base + way];
            }
        }
        return nullptr;
    }

    /// An empty block with room for MAX_BLOCK_SIZE instructions, to decode into and pass to Store
    BasicBlock* NewBlock(u32 pc) {
        new_block_.start_pc = pc;
        new_block_.end_pc = pc;
        new_block_.inst_count = 0;
        new_block_.exec_count = 0;
        new_block_.flags = 0;
        new_block_.chain_targets = {};
        return &new_block_;
    }

    /// Copies a decoded block into the cache, in place of the one for the same PC or of the LRU
    /// victim. MUST NOT be called while a block is executing, because it reuses their space.
    BasicBlock* Store(const BasicBlock& block) {
        const u32 set_idx = GetSetIndex(block.start_pc);
        const u32 base = set_idx * CACHE_WAYS;

        u32 way = 0;
        while (way < CACHE_WAYS && tags_[base + way] != block.start_pc) {
            ++way;
        }
        if (way == CACHE_WAYS) {
            way = GetLRUVictim(set_idx);
        }
        if (tags_[base + way] != INVALID_TAG) {
            tags_[base + way] = INVALID_TAG;
            Release(*blocks_[base + way]);
        }

        BasicBlock* stored = Allocate(block.inst_count);
        std::memcpy(static_cast<void*>(stored), &block, BytesFor(block.inst_count));
        tags_[base + way] = block.start_pc;
        blocks_[base + way] = stored;
        UpdateLRU(set_idx, way);
        return stored;
    }

private:
    static constexpr u32 NO_BLOCK = 0xFFFFFFFF;

    /// Drops an entry whose block ends after the address
    void InvalidateIfAfter(size_t index, u32 addr) {
        if (blocks_[index]->end_pc > addr) {
            tags_[index] = INVALID_TAG;
            Release(*blocks_[index]);
        }
    }

    /// Size of a block with this many instructions and the EndBlock terminator
    static constexpr size_t BytesFor(size_t inst_count) {
        const size_t bytes =
            offsetof(BasicBlock, instructions) + (inst_count + 1) * sizeof(DecodedInst);
        return (bytes + alignof(BasicBlock) - 1) & ~(alignof(BasicBlock) - 1);
    }

    BasicBlock* At(u32 offset) {
        return reinterpret_cast<BasicBlock*>(&store_[offset]);
    }

    /// Stops other blocks from chaining to a block, and the block from chaining to others
    static void Disable(BasicBlock& block) {
        block.inst_count = 0;
        block.chain_targets = {};
    }

    /// Frees the space of a block. An SVC can do this to the block that is executing, which then
    /// still writes to its exec_count and flags. The link is in start_pc for that reason.
    void Release(BasicBlock& block) {
        const u32 inst_count = block.inst_count;
        Disable(block);
        block.start_pc = free_[inst_count];
        free_[inst_count] =
            static_cast<u32>(reinterpret_cast<const std::byte*>(&block) - store_.data());
    }

    BasicBlock* Allocate(u32 inst_count) {
        if (free_[inst_count] != NO_BLOCK) {
            BasicBlock* block = At(free_[inst_count]);
            free_[inst_count] = block->start_pc;
            return block;
        }
        const size_t bytes = BytesFor(inst_count);
        if (used_ + bytes > CACHE_STORE_BYTES) {
            Clear();
        }
        BasicBlock* block = At(static_cast<u32>(used_));
        used_ += bytes;
        return block;
    }

    /// Hash a PC to a set index. Multiply-xor-shift spreads the aligned,
    /// clustered PCs of real code across sets better than bit extraction.
    static u32 GetSetIndex(u32 pc) {
        constexpr u32 HASH_MULT = 0x9E3779B9; // 2^32 / golden ratio
        u32 hash = pc * HASH_MULT;
        hash ^= (hash >> 16);
        return (hash >> 4) & (CACHE_SETS - 1);
    }

    /// Update LRU state when way is accessed
    void UpdateLRU(u32 set_idx, u32 accessed_way) {
        // Simple pseudo-LRU using a 4-bit field per set
        // Bit i is set if way i was recently used
        u8& lru = lru_state_[set_idx];
        lru |= (1 << accessed_way);
        if (lru == 0x0F) {
            // All ways recently used, clear except accessed
            lru = (1 << accessed_way);
        }
    }

    /// Get LRU victim for eviction
    u32 GetLRUVictim(u32 set_idx) {
        u8 lru = lru_state_[set_idx];
        // Find first way that wasn't recently used
        for (u32 way = 0; way < CACHE_WAYS; ++way) {
            if (!(lru & (1 << way))) {
                return way;
            }
        }
        // All recently used, pick way 0
        return 0;
    }

    // Tags hold the full PC, so a match needs no start_pc re-check. Split from
    // the blocks (structure-of-arrays): a 4-way set probe touches one cache
    // line of tags instead of 4 far-apart block headers.
    std::array<u32, CACHE_SIZE> tags_;
    std::array<BasicBlock*, CACHE_SIZE> blocks_;
    std::array<u8, CACHE_SETS> lru_state_;

    std::array<u32, MAX_BLOCK_SIZE> free_; // First free block per inst_count, as store offsets
    size_t used_ = 0;                      // Bytes of the store handed out so far
    BasicBlock new_block_;
    alignas(BasicBlock) std::array<std::byte, CACHE_STORE_BYTES> store_;
};

} // namespace Core::FastInterp
