#include "EzProtectorRuntime.h"
#include <stdlib.h>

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

    if (!mod || !mod->bytecode || !mod->decode_table || mod->bytecode_len == 0 || arg_count < mod->param_count)
    {
        res.status = EZPROT_ERR_INVALID_ARG;
        return res;
    }

    if (__ezprot_crc32c(mod->bytecode, mod->bytecode_len) != mod->expected_crc32c)
    {
        res.status = EZPROT_ERR_TAMPER;
        return res;
    }

    uint8_t stack_code[4096];
    uint8_t *code = stack_code;
    if (mod->bytecode_len > sizeof(stack_code))
    {
        code = (uint8_t *)malloc(mod->bytecode_len);
        if (!code)
        {
            res.status = EZPROT_ERR_INVALID_ARG;
            return res;
        }
    }
    for (size_t i = 0; i < mod->bytecode_len; ++i)
    {
        code[i] = mod->bytecode[i];
    }
    __ezprot_apply_keystream(code, mod->bytecode_len, mod->rolling_key_seed);

    uint64_t stack_locals[64];
    size_t local_cap = mod->local_slot_count > 64U ? mod->local_slot_count : 64U;
    uint64_t *locals = stack_locals;
    if (local_cap > 64U)
    {
        locals = (uint64_t *)calloc(local_cap, sizeof(uint64_t));
        if (!locals)
        {
            if (code != stack_code) free(code);
            res.status = EZPROT_ERR_INVALID_ARG;
            return res;
        }
    }
    for (size_t i = 0; i < local_cap; ++i)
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

        case EZPROT_OP_CHECK_INTEGRITY:
        {
            /* Code-entangled integrity (REQ-INT-02): fold CRC32C delta into stack top / PC without a boolean branch. */
            if (pc + 12U > mod->bytecode_len || sp == 0)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint32_t expected_crc = ezprot_read_u32(code, pc);
            const uint64_t target_addr = ezprot_read_u64(code, pc + 4U);
            pc += 12U;
            if (target_addr != 0ULL)
            {
                const uint32_t actual_crc = __ezprot_crc32c((const uint8_t *)(uintptr_t)target_addr, 16U);
                const uint32_t delta = actual_crc ^ expected_crc;
                stack[sp - 1] ^= (uint64_t)delta;
                pc = (size_t)((uint64_t)pc + ((uint64_t)delta & 0xFFFFULL));
            }
            break;
        }

        case EZPROT_OP_CALL_NATIVE:
        {
            if (pc + 5U > mod->bytecode_len)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint32_t target_idx = ezprot_read_u32(code, pc);
            const uint8_t argc = code[pc + 4U];
            pc += 5U;
            if (!mod->native_targets || (size_t)target_idx >= mod->native_target_count || sp < (size_t)argc)
            {
                res.status = EZPROT_ERR_INVALID_ARG;
                res.fault_pc = cur_pc;
                return res;
            }
            uint64_t call_args[8] = { 0 };
            for (uint8_t i = 0; i < argc && i < 8U; ++i)
            {
                call_args[argc - 1U - i] = stack[--sp];
            }
            typedef uint64_t (*EzProtNativeFn0)(void);
            typedef uint64_t (*EzProtNativeFn1)(uint64_t);
            typedef uint64_t (*EzProtNativeFn2)(uint64_t, uint64_t);
            typedef uint64_t (*EzProtNativeFn3)(uint64_t, uint64_t, uint64_t);
            typedef uint64_t (*EzProtNativeFn4)(uint64_t, uint64_t, uint64_t, uint64_t);
            const void *fn_ptr = mod->native_targets[target_idx];
            uint64_t ret_val = 0ULL;
            if (fn_ptr)
            {
                if (argc == 0U) ret_val = ((EzProtNativeFn0)fn_ptr)();
                else if (argc == 1U) ret_val = ((EzProtNativeFn1)fn_ptr)(call_args[0]);
                else if (argc == 2U) ret_val = ((EzProtNativeFn2)fn_ptr)(call_args[0], call_args[1]);
                else if (argc == 3U) ret_val = ((EzProtNativeFn3)fn_ptr)(call_args[0], call_args[1], call_args[2]);
                else ret_val = ((EzProtNativeFn4)fn_ptr)(call_args[0], call_args[1], call_args[2], call_args[3]);
            }
            stack[sp++] = ret_val;
            break;
        }

        case EZPROT_OP_VM_NESTED_CALL:
        {
            if (pc + 5U > mod->bytecode_len)
            {
                res.status = EZPROT_ERR_STACK;
                res.fault_pc = cur_pc;
                return res;
            }
            const uint32_t mod_idx = ezprot_read_u32(code, pc);
            const uint8_t argc = code[pc + 4U];
            pc += 5U;
            if (!mod->nested_modules || (size_t)mod_idx >= mod->nested_module_count || sp < (size_t)argc)
            {
                res.status = EZPROT_ERR_INVALID_ARG;
                res.fault_pc = cur_pc;
                return res;
            }
            uint64_t call_args[8] = { 0 };
            for (uint8_t i = 0; i < argc && i < 8U; ++i)
            {
                call_args[argc - 1U - i] = stack[--sp];
            }
            const EzProtVmExecResult nested_res =
                __ezprot_vm_execute(mod->nested_modules[mod_idx], call_args, (size_t)argc);
            if (nested_res.status != EZPROT_OK)
            {
                return nested_res;
            }
            stack[sp++] = nested_res.value;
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

EzProtVmExecResult __ezprot_vm_execute_hardened(const EzProtVmModule *mod, const uint64_t *args, size_t arg_count)
{
    return __ezprot_vm_execute(mod, args, arg_count);
}

EzProtVmExecResult __ezprot_vm_execute_fast(const EzProtVmFastModule *mod, const uint64_t *args, size_t arg_count)
{
    EzProtVmExecResult res;
    res.value = 0ULL;
    res.status = EZPROT_ERR_INVALID_ARG;
    res.fault_pc = 0U;

    if (!mod || !mod->insns || mod->insn_count == 0U)
    {
        return res;
    }

    uint64_t regs[64];
    for (size_t i = 0; i < 64U; ++i)
    {
        regs[i] = (args && i < arg_count && i < mod->param_count) ? args[i] : 0ULL;
    }

    size_t pc = 0U;
    while (pc < mod->insn_count)
    {
        const uint32_t word = mod->insns[pc++];
        const uint8_t raw_op = (uint8_t)(word & 0xFFU);
        const uint8_t dst = (uint8_t)((word >> 8) & 0x3FU);
        const uint8_t src1 = (uint8_t)((word >> 16) & 0x3FU);
        const uint8_t src2 = (uint8_t)((word >> 24) & 0x3FU);
        const uint8_t op = mod->decode_table ? mod->decode_table[raw_op] : raw_op;

        switch (op)
        {
        case EZPROT_OP_NOP:
            break;
        case EZPROT_OP_ADD:
            regs[dst] = regs[src1] + regs[src2];
            break;
        case EZPROT_OP_SUB:
            regs[dst] = regs[src1] - regs[src2];
            break;
        case EZPROT_OP_MUL:
        case EZPROT_OP_IMUL:
            regs[dst] = regs[src1] * regs[src2];
            break;
        case EZPROT_OP_AND:
            regs[dst] = regs[src1] & regs[src2];
            break;
        case EZPROT_OP_OR:
            regs[dst] = regs[src1] | regs[src2];
            break;
        case EZPROT_OP_XOR:
            regs[dst] = regs[src1] ^ regs[src2];
            break;
        case EZPROT_OP_SHL:
            regs[dst] = regs[src1] << (regs[src2] & 63U);
            break;
        case EZPROT_OP_SHR:
            regs[dst] = regs[src1] >> (regs[src2] & 63U);
            break;
        case EZPROT_OP_RET:
            res.value = regs[dst];
            res.status = EZPROT_OK;
            return res;
        case EZPROT_OP_HALT:
            res.value = regs[0];
            res.status = EZPROT_OK;
            return res;
        default:
            res.status = EZPROT_ERR_BAD_OPCODE;
            res.fault_pc = (uint32_t)(pc - 1U);
            return res;
        }
    }

    res.status = EZPROT_ERR_STACK;
    res.fault_pc = (uint32_t)pc;
    return res;
}

void __ezprot_decrypt_string_poly(char *dst, const uint8_t *enc, size_t len, uint64_t key_seed, uint8_t cipher_id)
{
    if (!dst || !enc || len == 0U)
    {
        return;
    }
    uint64_t state = key_seed ? key_seed : 1ULL;
    for (size_t i = 0U; i < len; ++i)
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        const uint8_t k = (uint8_t)((state >> ((i & 7U) * 8U)) & 0xFFU);
        const uint8_t c = enc[i];
        uint8_t p = 0U;
        switch (cipher_id & 3U)
        {
        case 0U:
            p = (uint8_t)(c ^ k);
            break;
        case 1U:
            p = (uint8_t)((c - k) & 0xFFU);
            break;
        case 2U:
            p = (uint8_t)(((c - (uint8_t)(i * 13U)) & 0xFFU) ^ k);
            break;
        default:
            p = (uint8_t)(((uint8_t)(c ^ k) >> 3) | ((uint8_t)(c ^ k) << 5));
            break;
        }
        dst[i] = (char)p;
    }
}

void __ezprot_sha256(const uint8_t *data, size_t len, uint8_t out_digest[32])
{
    static const uint32_t k[64] = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
    };
    uint32_t h[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    uint8_t block[64];
    size_t pos = 0U;
    uint64_t total_bits = (uint64_t)len * 8ULL;
    int padded_end = 0;

    while (!padded_end)
    {
        size_t chunk = (pos + 64U <= len) ? 64U : (len > pos ? len - pos : 0U);
        for (size_t i = 0U; i < 64U; ++i)
        {
            block[i] = (i < chunk) ? data[pos + i] : 0U;
        }
        pos += chunk;
        if (chunk < 64U)
        {
            if (chunk < 56U)
            {
                block[chunk] = 0x80U;
                for (int b = 0; b < 8; ++b)
                {
                    block[56 + b] = (uint8_t)((total_bits >> ((7 - b) * 8)) & 0xFFU);
                }
                padded_end = 1;
            }
            else
            {
                block[chunk] = 0x80U;
                len = 0U;
                pos = 0U;
                chunk = 0U;
                /* Next iteration emits final length block. */
            }
        }
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
        {
            w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
                   ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i)
        {
            uint32_t s0 = ((w[i - 15] >> 7) | (w[i - 15] << 25)) ^ ((w[i - 15] >> 18) | (w[i - 15] << 14)) ^ (w[i - 15] >> 3);
            uint32_t s1 = ((w[i - 2] >> 17) | (w[i - 2] << 15)) ^ ((w[i - 2] >> 19) | (w[i - 2] << 13)) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i)
        {
            uint32_t S1 = ((e >> 6) | (e << 26)) ^ ((e >> 11) | (e << 21)) ^ ((e >> 25) | (e << 7));
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = ((a >> 2) | (a << 30)) ^ ((a >> 13) | (a << 19)) ^ ((a >> 22) | (a << 10));
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    for (int i = 0; i < 8; ++i)
    {
        out_digest[i * 4] = (uint8_t)((h[i] >> 24) & 0xFFU);
        out_digest[i * 4 + 1] = (uint8_t)((h[i] >> 16) & 0xFFU);
        out_digest[i * 4 + 2] = (uint8_t)((h[i] >> 8) & 0xFFU);
        out_digest[i * 4 + 3] = (uint8_t)(h[i] & 0xFFU);
    }
}

void __ezprot_decrypt_string_inplace(uint8_t *buf, size_t len, uint64_t seed, uint8_t cipher_id, uint8_t *decrypted_flag)
{
    if (!buf || !decrypted_flag || *decrypted_flag != 0 || len == 0)
    {
        return;
    }

    uint64_t state = seed;
    for (size_t i = 0; i < len; ++i)
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        const uint8_t k = (uint8_t)((state >> ((i & 7U) * 8U)) & 0xFFU);
        switch (cipher_id & 3U)
        {
        case 0:
            buf[i] = (uint8_t)(buf[i] ^ k);
            break;
        case 1:
            buf[i] = (uint8_t)(buf[i] - k);
            break;
        case 2:
            buf[i] = (uint8_t)(((uint8_t)(buf[i] - (uint8_t)(i * 13U))) ^ k);
            break;
        default:
        {
            const uint8_t t = (uint8_t)(buf[i] ^ k);
            buf[i] = (uint8_t)((t >> 3) | (t << 5));
            break;
        }
        }
    }
    *decrypted_flag = 1;
}

uint64_t __ezprot_vm_invoke(const uint8_t *bytecode,
                            size_t bytecode_len,
                            uint64_t rolling_key_seed,
                            uint32_t expected_crc32c,
                            uint32_t param_count,
                            uint32_t local_slot_count,
                            const uint8_t *decode_table,
                            const uint64_t *args,
                            size_t arg_count)
{
    EzProtVmModule mod;
    mod.bytecode = bytecode;
    mod.bytecode_len = bytecode_len;
    mod.rolling_key_seed = rolling_key_seed;
    mod.expected_crc32c = expected_crc32c;
    mod.param_count = param_count;
    mod.local_slot_count = local_slot_count;
    mod.decode_table = decode_table;
    mod.native_targets = NULL;
    mod.native_target_count = 0;
    mod.nested_modules = NULL;
    mod.nested_module_count = 0;

    const EzProtVmExecResult res = __ezprot_vm_execute(&mod, args, arg_count);
    return res.value;
}
