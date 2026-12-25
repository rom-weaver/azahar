// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <nihstro/shader_bytecode.h>
#include <wasm_simd128.h>
#include "common/common_types.h"
#include "video_core/pica/shader_setup.h"
#include "video_core/pica/shader_unit.h"
#include "video_core/pica_types.h"

/**
 * WebAssembly has no shader JIT, so lit draws run on the shader interpreter. These are the
 * instructions that vertex shaders spend their time in, on whole vectors instead of one component
 * at a time. They must give the same results as RunInterpreter, which still runs all the others.
 */
namespace Pica::Shader::Simd {

/// Byte shuffle for each value of a swizzle selector. Component 0 is in its top two bits.
constexpr auto SWIZZLES = [] {
    std::array<std::array<u8, 16>, 256> table{};
    for (u32 selector = 0; selector < 256; ++selector) {
        for (u32 byte = 0; byte < 16; ++byte) {
            const u32 component = (selector >> (6 - 2 * (byte / 4))) & 3;
            table[selector][byte] = static_cast<u8>(component * 4 + byte % 4);
        }
    }
    return table;
}();

/// Select mask for each value of a destination mask. Component 0 is its top bit.
constexpr auto DEST_MASKS = [] {
    std::array<std::array<u32, 4>, 16> table{};
    for (u32 mask = 0; mask < 16; ++mask) {
        for (u32 component = 0; component < 4; ++component) {
            table[mask][component] = (mask & (8 >> component)) ? 0xFFFFFFFF : 0;
        }
    }
    return table;
}();

/// A source operand, swizzled and negated as its bits in the swizzle pattern say
template <u32 SelectorShift, u32 NegateBit>
inline v128_t LoadSource(const void* reg, u32 pattern) {
    const v128_t swizzled = wasm_i8x16_swizzle(
        wasm_v128_load(reg), wasm_v128_load(SWIZZLES[(pattern >> SelectorShift) & 0xFF].data()));
    return wasm_v128_xor(swizzled, wasm_u32x4_splat(((pattern >> NegateBit) & 1) << 31));
}

/// f24::operator*, which gives 0 instead of NaN when multiplying 0 by inf
inline v128_t Mul(v128_t a, v128_t b) {
    const v128_t result = wasm_f32x4_mul(a, b);
    const v128_t is_nan = wasm_f32x4_ne(result, result);
    if (wasm_v128_any_true(is_nan)) [[unlikely]] {
        const v128_t inputs_valid = wasm_v128_and(wasm_f32x4_eq(a, a), wasm_f32x4_eq(b, b));
        return wasm_v128_andnot(result, wasm_v128_and(is_nan, inputs_valid));
    }
    return result;
}

/// Adds up the first `Components` of a * b in order, starting from zero
template <u32 Components>
inline v128_t Dot(v128_t a, v128_t b) {
    const v128_t product = Mul(a, b);
    float sum = 0.f + wasm_f32x4_extract_lane(product, 0);
    sum += wasm_f32x4_extract_lane(product, 1);
    sum += wasm_f32x4_extract_lane(product, 2);
    if constexpr (Components == 4) {
        sum += wasm_f32x4_extract_lane(product, 3);
    }
    return wasm_f32x4_splat(sum);
}

/**
 * Runs instructions from program_counter on, until it meets one that it leaves to RunInterpreter
 * or has run one that ends a scope.
 * @param scope_ends Addresses at which the innermost scopes end
 * @returns The address after the last instruction that it ran
 */
inline u32 RunInstructions(const ShaderSetup& setup, ShaderUnit& state, u32 program_counter,
                           const std::array<u32, 3>& scope_ends) {
    using OpCode = nihstro::OpCode;

    const auto& program_code = setup.GetProgramCode();
    const auto& swizzle_data = setup.GetSwizzleData();
    const auto& uniforms = setup.uniforms;
    auto& output = state.output[state.output_bank];

    alignas(16) static constexpr std::array<float, 4> ones{1.f, 1.f, 1.f, 1.f};

    // Inputs and temporaries, which follow each other
    static_assert(ShaderUnit::TemporaryOffset(0) == ShaderUnit::InputOffset(0x10));
    const auto low_register = [&](u32 reg) -> const void* {
        return reinterpret_cast<const u8*>(&state) + ShaderUnit::InputOffset(reg);
    };
    // Also uniforms, which can have an address register added to their index
    const auto any_register = [&](u32 reg, u32 address_register_index) -> const void* {
        if (reg < 0x20) {
            return low_register(reg);
        }
        u32 index = reg - 0x20;
        if (address_register_index != 0) {
            s32 offset = state.address_registers[address_register_index - 1];
            if (offset < std::numeric_limits<s8>::min() || offset > std::numeric_limits<s8>::max())
                [[unlikely]] {
                offset = 0;
            }
            index = (index + offset) & 0x7F;
            // If the index is above 96, the result is all one.
            if (index >= 96) [[unlikely]] {
                return ones.data();
            }
        }
        return &uniforms.f[index];
    };

    // The last instruction of the program code always counts as an END
    while (program_counter < MAX_PROGRAM_CODE_LENGTH - 1) {
        const u32 instr = program_code[program_counter];
        const u32 opcode = instr >> 26;

        u32 pattern;
        u32 dest_index;
        v128_t result;
        if (opcode >= static_cast<u32>(OpCode::Id::MADI)) {
            // MADI has its wide source third, MAD (0x38 and up) second
            const bool is_inverted = opcode < static_cast<u32>(OpCode::Id::MAD);
            const u32 address_register_index = (instr >> 22) & 3;
            pattern = swizzle_data[instr & 0x1F];
            dest_index = (instr >> 24) & 0x1F;
            const v128_t src1 = LoadSource<5, 4>(low_register((instr >> 17) & 0x1F), pattern);
            const v128_t src2 = LoadSource<14, 13>(
                is_inverted ? low_register((instr >> 12) & 0x1F)
                            : any_register((instr >> 10) & 0x7F, address_register_index),
                pattern);
            const v128_t src3 = LoadSource<23, 22>(
                is_inverted ? any_register((instr >> 5) & 0x7F, address_register_index)
                            : low_register((instr >> 5) & 0x1F),
                pattern);
            result = wasm_f32x4_add(Mul(src1, src2), src3);
        } else {
            pattern = swizzle_data[instr & 0x7F];
            dest_index = (instr >> 21) & 0x1F;
            const u32 address_register_index = (instr >> 19) & 3;
            const auto src1 = [&] {
                return LoadSource<5, 4>(any_register((instr >> 12) & 0x7F, address_register_index),
                                        pattern);
            };
            const auto src2 = [&] {
                return LoadSource<14, 13>(low_register((instr >> 7) & 0x1F), pattern);
            };
            // The I forms have their wide source second
            const auto src1_inverted = [&] {
                return LoadSource<5, 4>(low_register((instr >> 14) & 0x1F), pattern);
            };
            const auto src2_inverted = [&] {
                return LoadSource<14, 13>(any_register((instr >> 7) & 0x7F, address_register_index),
                                          pattern);
            };
            const v128_t one = wasm_f32x4_const_splat(1.f);

            switch (static_cast<OpCode::Id>(opcode)) {
            case OpCode::Id::ADD:
                result = wasm_f32x4_add(src1(), src2());
                break;
            case OpCode::Id::MUL:
                result = Mul(src1(), src2());
                break;
            case OpCode::Id::DP3:
                result = Dot<3>(src1(), src2());
                break;
            case OpCode::Id::DP4:
                result = Dot<4>(src1(), src2());
                break;
            case OpCode::Id::DPH:
                result = Dot<4>(wasm_f32x4_replace_lane(src1(), 3, 1.f), src2());
                break;
            case OpCode::Id::DPHI:
                result = Dot<4>(wasm_f32x4_replace_lane(src1_inverted(), 3, 1.f), src2_inverted());
                break;
            case OpCode::Id::MAX:
                // pmax(b, a) is a > b ? a : b, which matches how hardware treats NaN
                result = wasm_f32x4_pmax(src2(), src1());
                break;
            case OpCode::Id::MIN:
                result = wasm_f32x4_pmin(src2(), src1());
                break;
            case OpCode::Id::SGE:
                result = wasm_v128_and(wasm_f32x4_ge(src1(), src2()), one);
                break;
            case OpCode::Id::SGEI:
                result = wasm_v128_and(wasm_f32x4_ge(src1_inverted(), src2_inverted()), one);
                break;
            case OpCode::Id::SLT:
                result = wasm_v128_and(wasm_f32x4_lt(src1(), src2()), one);
                break;
            case OpCode::Id::SLTI:
                result = wasm_v128_and(wasm_f32x4_lt(src1_inverted(), src2_inverted()), one);
                break;
            case OpCode::Id::FLR:
                result = wasm_f32x4_floor(src1());
                break;
            case OpCode::Id::RCP:
                result = wasm_f32x4_splat(1.f / wasm_f32x4_extract_lane(src1(), 0));
                break;
            case OpCode::Id::RSQ:
                result = wasm_f32x4_splat(1.f / std::sqrt(wasm_f32x4_extract_lane(src1(), 0)));
                break;
            case OpCode::Id::MOV:
                result = src1();
                break;
            default:
                return program_counter;
            }
        }

        void* const dest =
            dest_index < 0x10 ? &output[dest_index] : &state.temporary[dest_index - 0x10];
        const v128_t mask = wasm_v128_load(DEST_MASKS[pattern & 0xF].data());
        wasm_v128_store(dest, wasm_v128_bitselect(result, wasm_v128_load(dest), mask));

        ++program_counter;
        if (program_counter == scope_ends[0] || program_counter == scope_ends[1] ||
            program_counter == scope_ends[2]) {
            break;
        }
    }
    return program_counter;
}

} // namespace Pica::Shader::Simd
