#include "EzProtectorRuntime.h"

/* =========================================================================
 * Deterministic PRNG (SplitMix64 + Xoshiro256**) matching DeterministicRng
 * ========================================================================= */

static uint64_t ezprot_rotl64(uint64_t x, int k)
{
    return (x << k) | (x >> (64 - k));
}

static uint64_t ezprot_splitmix64(uint64_t *state)
{
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

typedef struct EzProtRng
{
    uint64_t s[4];
} EzProtRng;

static void ezprot_rng_seed(EzProtRng *rng, uint64_t seed)
{
    uint64_t sm = seed;
    for (int i = 0; i < 4; ++i)
    {
        rng->s[i] = ezprot_splitmix64(&sm);
    }
    if ((rng->s[0] | rng->s[1] | rng->s[2] | rng->s[3]) == 0ULL)
    {
        rng->s[0] = 0x9E3779B97F4A7C15ULL;
    }
}

static uint64_t ezprot_rng_next(EzProtRng *rng)
{
    const uint64_t result = ezprot_rotl64(rng->s[1] * 5ULL, 7) * 9ULL;
    const uint64_t t = rng->s[1] << 17;

    rng->s[2] ^= rng->s[0];
    rng->s[3] ^= rng->s[1];
    rng->s[1] ^= rng->s[2];
    rng->s[0] ^= rng->s[3];

    rng->s[2] ^= t;
    rng->s[3] = ezprot_rotl64(rng->s[3], 45);
    return result;
}

/* =========================================================================
 * Integrity & Stream Decryption Primitives
 * ========================================================================= */

uint32_t __ezprot_crc32c(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    if (!data && len > 0)
    {
        return 0;
    }
    for (size_t i = 0; i < len; ++i)
    {
        crc ^= (uint32_t)data[i];
        for (int bit = 0; bit < 8; ++bit)
        {
            const uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0x82F63B78U & mask);
        }
    }
    return ~crc;
}

uint64_t __ezprot_fnv1a64(const uint8_t *data, size_t len)
{
    uint64_t hash = 14695981039346656037ULL;
    if (!data && len > 0)
    {
        return hash;
    }
    for (size_t i = 0; i < len; ++i)
    {
        hash ^= (uint64_t)data[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

int __ezprot_verify_region(const uint8_t *data, size_t len, uint64_t expected_digest, uint32_t algo)
{
    uint64_t actual = 0;
    if (algo == EZPROT_ALGO_CRC32C)
    {
        actual = (uint64_t)__ezprot_crc32c(data, len);
    }
    else if (algo == EZPROT_ALGO_FNV1A64)
    {
        actual = __ezprot_fnv1a64(data, len);
    }
    else
    {
        return EZPROT_ERR_INVALID_ARG;
    }
    return (actual == expected_digest) ? EZPROT_OK : EZPROT_ERR_TAMPER;
}

void __ezprot_apply_keystream(uint8_t *data, size_t len, uint64_t key_seed)
{
    if (!data || len == 0)
    {
        return;
    }
    EzProtRng rng;
    ezprot_rng_seed(&rng, key_seed);
    for (size_t i = 0; i < len; ++i)
    {
        data[i] ^= (uint8_t)(ezprot_rng_next(&rng) & 0xFFU);
    }
}

void __ezprot_decrypt_string(char *dst, const uint8_t *enc, size_t len, uint64_t key_seed)
{
    if (!dst)
    {
        return;
    }
    for (size_t i = 0; i < len; ++i)
    {
        dst[i] = enc ? (char)enc[i] : '\0';
    }
    __ezprot_apply_keystream((uint8_t *)dst, len, key_seed);
    dst[len] = '\0';
}

void __ezprot_wipe_buffer(volatile uint8_t *buf, size_t len)
{
    if (!buf)
    {
        return;
    }
    for (size_t i = 0; i < len; ++i)
    {
        buf[i] = 0;
    }
}

void __ezprot_tamper_trap(uint32_t reason_code)
{
    (void)reason_code;
    volatile uint32_t *null_ptr = (volatile uint32_t *)0;
    *null_ptr = reason_code;
}

/* =========================================================================
 * Portable Freestanding VM Interpreter
 * ========================================================================= */

static uint16_t ezprot_read_u16(const uint8_t *buf, size_t pc)
{
    return (uint16_t)buf[pc] | ((uint16_t)buf[pc + 1] << 8);
}

static uint32_t ezprot_read_u32(const uint8_t *buf, size_t pc)
{
    return (uint32_t)buf[pc] | ((uint32_t)buf[pc + 1] << 8) | ((uint32_t)buf[pc + 2] << 16) |
           ((uint32_t)buf[pc + 3] << 24);
}

static uint64_t ezprot_read_u64(const uint8_t *buf, size_t pc)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
    {
        v |= ((uint64_t)buf[pc + (size_t)i]) << (i * 8);
    }
    return v;
}

static uint64_t ezprot_mask_bits(uint64_t val, uint16_t bits)
{
    if (bits >= 64)
    {
        return val;
    }
    if (bits == 0)
    {
        return 0;
    }
    return val & ((1ULL << bits) - 1ULL);
}

static int64_t ezprot_sext(uint64_t val, uint16_t bits)
{
    if (bits == 0 || bits >= 64)
    {
        return (int64_t)val;
    }
    val = ezprot_mask_bits(val, bits);
    if (val & (1ULL << (bits - 1)))
    {
        val |= ~((1ULL << bits) - 1ULL);
    }
    return (int64_t)val;
}

typedef struct EzProtTryFrame
{
    uint32_t catch_pc;
    size_t stack_depth;
} EzProtTryFrame;

EzProtVmExecResult __ezprot_vm_execute(const EzProtVmModule *mod, const uint64_t *args, size_t arg_count)
{
    EzProtVmExecResult res;
    res.value = 0;
    res.status = EZPROT_OK;
    res.fault_pc = 0;

    if (!mod || !mod->bytecode || !mod->decode_table || mod->bytecode_len == 0 || mod->bytecode_len > 4096U ||
        mod->local_slot_count > 64U || arg_count < mod->param_count)
    {
        res.status = EZPROT_ERR_INVALID_ARG;
        return res;
    }

    if (__ezprot_crc32c(mod->bytecode, mod->bytecode_len) != mod->expected_crc32c)
    {
        res.status = EZPROT_ERR_TAMPER;
        return res;
    }

    uint8_t code[4096];
    for (size_t i = 0; i < mod->bytecode_len; ++i)
    {
        code[i] = mod->bytecode[i];
    }
    __ezprot_apply_keystream(code, mod->bytecode_len, mod->rolling_key_seed);

    uint64_t locals[64];
    for (size_t i = 0; i < 64; ++i)
    {
        locals[i] = (i < mod->param_count && args) ? args[i] : 0ULL;
    }

    uint64_t stack[128];
    size_t sp = 0;
    uint64_t hw_stack[64];
    size_t hw_sp = 0;
    EzProtTryFrame try_stack[16];
    size_t try_sp = 0;

    uint64_t pending_exc = 0;
    uint64_t pending_rtti = 0;
    uint32_t prev_block_id = 0;
    size_t pc = 0;

    while (pc < mod->bytecode_len)
    {
        const uint32_t cur_pc = (uint32_t)pc;
        const uint8_t op = mod->decode_table[code[pc++]];
        if (op == EZPROT_OP_UNMAPPED)
        {
            res.status = EZPROT_ERR_BAD_OPCODE;
            res.fault_pc = cur_pc;
            return res;
        }

        switch (op)
        {
        case EZPROT_OP_NOP:
            break;

        case EZPROT_OP_HALT:
        case EZPROT_OP_TRAP:
            res.status = EZPROT_ERR_TRAP;
            res.fault_pc = cur_pc;
            return res;

        case EZPROT_OP_PUSH_IMM:
            if (pc + 8 > mod->bytecode_len || sp >= 128)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            stack[sp++] = ezprot_read_u64(code, pc);
            pc += 8;
            break;

        case EZPROT_OP_LOAD_LOCAL:
        {
            if (pc + 2 > mod->bytecode_len || sp >= 128)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint16_t slot = ezprot_read_u16(code, pc);
            pc += 2;
            if (slot >= mod->local_slot_count)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            stack[sp++] = locals[slot];
            break;
        }

        case EZPROT_OP_STORE_LOCAL:
        {
            if (pc + 2 > mod->bytecode_len || sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint16_t slot = ezprot_read_u16(code, pc);
            pc += 2;
            if (slot >= mod->local_slot_count)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            locals[slot] = stack[--sp];
            break;
        }

        case EZPROT_OP_DUP:
            if (sp == 0 || sp >= 128)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            stack[sp] = stack[sp - 1];
            ++sp;
            break;

        case EZPROT_OP_POP:
            if (sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            --sp;
            break;

        case EZPROT_OP_SET_PREV_BLOCK:
            if (pc + 4 > mod->bytecode_len)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            prev_block_id = ezprot_read_u32(code, pc);
            pc += 4;
            break;

        case EZPROT_OP_PHI_SELECT:
        {
            if (pc + 2 > mod->bytecode_len || sp >= 128)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint16_t count = ezprot_read_u16(code, pc);
            pc += 2;
            uint64_t chosen = 0;
            bool found = false;
            for (uint16_t i = 0; i < count; ++i)
            {
                if (pc + 6 > mod->bytecode_len)
                {
                    res.status = EZPROT_ERR_STACK;
                    res.fault_pc = cur_pc;
                    return res;
                }
                const uint32_t pred_id = ezprot_read_u32(code, pc);
                const uint16_t src_slot = ezprot_read_u16(code, pc + 4);
                pc += 6;
                if (!found && pred_id == prev_block_id && src_slot < mod->local_slot_count)
                {
                    chosen = locals[src_slot];
                    found = true;
                }
            }
            stack[sp++] = chosen;
            break;
        }

        case EZPROT_OP_SELECT:
        {
            if (sp < 3)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint64_t f_val = stack[--sp];
            const uint64_t t_val = stack[--sp];
            const uint64_t cond = stack[--sp];
            stack[sp++] = (cond != 0) ? t_val : f_val;
            break;
        }

        case EZPROT_OP_PUSH_MEM:
            if (sp == 0 || hw_sp >= 64)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            hw_stack[hw_sp++] = stack[--sp];
            break;

        case EZPROT_OP_POP_MEM:
            if (hw_sp == 0 || sp >= 128)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            stack[sp++] = hw_stack[--hw_sp];
            break;

        case EZPROT_OP_JUMP:
        {
            if (pc + 4 > mod->bytecode_len)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            pc = (size_t)ezprot_read_u32(code, pc);
            break;
        }

        case EZPROT_OP_JUMP_IF_ZERO:
        case EZPROT_OP_JUMP_IF_NON_ZERO:
        {
            if (pc + 4 > mod->bytecode_len || sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint32_t target = ezprot_read_u32(code, pc);
            pc += 4;
            const uint64_t cond = stack[--sp];
            const bool take = (op == EZPROT_OP_JUMP_IF_ZERO) ? (cond == 0) : (cond != 0);
            if (take)
            {
                pc = (size_t)target;
            }
            break;
        }

        case EZPROT_OP_TRY_ENTER:
        {
            if (pc + 4 > mod->bytecode_len || try_sp >= 16)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            try_stack[try_sp].catch_pc = ezprot_read_u32(code, pc);
            try_stack[try_sp].stack_depth = sp;
            ++try_sp;
            pc += 4;
            break;
        }

        case EZPROT_OP_TRY_LEAVE:
            if (try_sp > 0)
            {
                --try_sp;
            }
            break;

        case EZPROT_OP_CATCH_LAND:
        {
            if (pc + 2 > mod->bytecode_len || sp >= 128)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint16_t filter_count = ezprot_read_u16(code, pc);
            pc += 2;
            bool matched = (filter_count == 0);
            for (uint16_t fi = 0; fi < filter_count; ++fi)
            {
                if (pc + 8 > mod->bytecode_len)
                {
                    res.status = EZPROT_ERR_STACK;
                    res.fault_pc = cur_pc;
                    return res;
                }
                const uint64_t filter_id = ezprot_read_u64(code, pc);
                pc += 8;
                if (filter_id == 0 || filter_id == pending_rtti)
                {
                    matched = true;
                }
            }
            if (!matched)
            {
                if (try_sp == 0)
                {
                    res.status = EZPROT_ERR_UNCAUGHT_EXC;
                    res.fault_pc = cur_pc;
                    return res;
                }
                --try_sp;
                sp = try_stack[try_sp].stack_depth;
                pc = (size_t)try_stack[try_sp].catch_pc;
                break;
            }
            stack[sp++] = pending_exc;
            break;
        }

        case EZPROT_OP_THROW_EXC:
        {
            if (pc + 8 > mod->bytecode_len || sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            pending_rtti = ezprot_read_u64(code, pc);
            pc += 8;
            pending_exc = stack[--sp];
            if (try_sp == 0)
            {
                res.status = EZPROT_ERR_UNCAUGHT_EXC;
                res.fault_pc = cur_pc;
                return res;
            }
            --try_sp;
            sp = try_stack[try_sp].stack_depth;
            pc = (size_t)try_stack[try_sp].catch_pc;
            break;
        }

        case EZPROT_OP_NOT:
            if (sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            stack[sp - 1] = ~stack[sp - 1];
            break;

        case EZPROT_OP_TRUNC:
        case EZPROT_OP_ZEXT:
        case EZPROT_OP_SEXT:
        {
            if (pc + 5 > mod->bytecode_len || sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint16_t src_bits = ezprot_read_u16(code, pc);
            const uint16_t dst_bits = ezprot_read_u16(code, pc + 2);
            pc += 5;
            if (op == EZPROT_OP_SEXT)
            {
                stack[sp - 1] = ezprot_mask_bits((uint64_t)ezprot_sext(stack[sp - 1], src_bits), dst_bits);
            }
            else
            {
                stack[sp - 1] = ezprot_mask_bits(stack[sp - 1], dst_bits);
            }
            break;
        }

        case EZPROT_OP_RET:
            if (sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            res.value = stack[sp - 1];
            res.status = EZPROT_OK;
            return res;

        default:
        {
            if (sp < 2)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint64_t rhs = stack[--sp];
            const uint64_t lhs = stack[--sp];
            uint64_t out = 0;
            if (op == EZPROT_OP_ADD) out = lhs + rhs;
            else if (op == EZPROT_OP_SUB) out = lhs - rhs;
            else if (op == EZPROT_OP_MUL || op == EZPROT_OP_IMUL) out = lhs * rhs;
            else if (op == EZPROT_OP_DIV) out = (rhs != 0) ? (lhs / rhs) : 0ULL;
            else if (op == EZPROT_OP_IDIV) out = (rhs != 0) ? (uint64_t)((int64_t)lhs / (int64_t)rhs) : 0ULL;
            else if (op == EZPROT_OP_REM) out = (rhs != 0) ? (lhs % rhs) : 0ULL;
            else if (op == EZPROT_OP_IREM) out = (rhs != 0) ? (uint64_t)((int64_t)lhs % (int64_t)rhs) : 0ULL;
            else if (op == EZPROT_OP_AND) out = lhs & rhs;
            else if (op == EZPROT_OP_OR) out = lhs | rhs;
            else if (op == EZPROT_OP_XOR) out = lhs ^ rhs;
            else if (op == EZPROT_OP_SHL) out = lhs << (rhs & 63U);
            else if (op == EZPROT_OP_SHR) out = lhs >> (rhs & 63U);
            else if (op == EZPROT_OP_SAR) out = (uint64_t)((int64_t)lhs >> (rhs & 63U));
            else if (op == EZPROT_OP_CMP_EQ) out = (lhs == rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_NE) out = (lhs != rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_SLT) out = ((int64_t)lhs < (int64_t)rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_SLE) out = ((int64_t)lhs <= (int64_t)rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_SGT) out = ((int64_t)lhs > (int64_t)rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_SGE) out = ((int64_t)lhs >= (int64_t)rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_ULT) out = (lhs < rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_ULE) out = (lhs <= rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_UGT) out = (lhs > rhs) ? 1ULL : 0ULL;
            else if (op == EZPROT_OP_CMP_UGE) out = (lhs >= rhs) ? 1ULL : 0ULL;
            else
            {
                res.status = EZPROT_ERR_BAD_OPCODE;
                res.fault_pc = cur_pc;
                return res;
            }
            stack[sp++] = out;
            break;
        }
        }
    }

    res.status = EZPROT_ERR_STACK;
    res.fault_pc = (uint32_t)pc;
    return res;
}
