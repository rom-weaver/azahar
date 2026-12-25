// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

// ARM Branch handlers: B, Bl, Bx, Blx, BlxImm

handle_B: {
    SET_PC(inst->branch.target); // Absolute target precomputed at decode
    goto chain;
}

handle_Bl: {
    state_.regs[14] = inst->branch.lr; // Precomputed at decode
    SET_PC(inst->branch.target);
    goto chain;
}

handle_Bx: {
    u32 target = state_.regs[inst->branch.rm];
    state_.thumb_mode = (target & 1) != 0;
    SET_PC(target & ~1u);
    goto chain;
}

handle_Blx: {
    // BLX register (immediate form is BlxImm); this is the ARM encoding, so
    // the block is ARM mode (Thumb BLX is ThumbBlxReg)
    state_.regs[14] = block->end_pc;
    u32 target = state_.regs[inst->branch.rm];
    state_.thumb_mode = (target & 1) != 0;
    SET_PC(target & ~1u);
    goto chain;
}

handle_BlxImm: {
    // ARM BLX immediate: target, LR, and destination mode precomputed at decode
    state_.regs[14] = inst->branch.lr;
    state_.thumb_mode = inst->branch.rm != 0;
    SET_PC(inst->branch.target);
    goto chain;
}
