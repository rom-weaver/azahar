// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

// Special handlers: Invalid, Nop, EndBlock, PcSetup,
// Conditional

handle_Invalid:
    // Invalid instruction - stop execution and leave the PC on it (decode put it in imm32)
    SET_PC(inst->imm32);
    executed += inst->ticks;
    goto done;

handle_Nop:
    ADVANCE_AND_DISPATCH();

handle_EndBlock:
    // Synthetic block terminator: chain straight to the next block instead of
    // returning to Run().
    SET_PC(block->end_pc);
    goto chain;

handle_PcSetup:
    // Materialize the precomputed PC into regs[15] for the next instruction, which
    // reads R15 as a source and couldn't be folded at decode. Zero ticks.
    state_.regs[15] = inst->imm32;
    DISPATCH();

handle_Conditional:
    if (!CheckCondition(inst->cond)) {
        DISPATCH();
    }
    goto* dispatch_table[inst->cond_opcode];
