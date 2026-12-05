#ifndef EZPROTECTOR_RUNTIME_H
#define EZPROTECTOR_RUNTIME_H

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Status codes returned by EzProtectorRuntime functions. */
#define EZPROT_OK 0
#define EZPROT_ERR_INVALID_ARG -1
#define EZPROT_ERR_TAMPER -2
#define EZPROT_ERR_BAD_OPCODE -3
#define EZPROT_ERR_STACK -4
#define EZPROT_ERR_UNCAUGHT_EXC -5
#define EZPROT_ERR_TRAP -6

/* Integrity digest algorithms matching EzProtector::ChecksumAlgorithm. */
#define EZPROT_ALGO_CRC32C 0U
#define EZPROT_ALGO_FNV1A64 1U

/* Canonical VM opcodes matching EzProtector::VmCanonicalOp. */
#define EZPROT_OP_NOP 0U
#define EZPROT_OP_PUSH_IMM 1U
#define EZPROT_OP_LOAD_LOCAL 2U
#define EZPROT_OP_STORE_LOCAL 3U
#define EZPROT_OP_DUP 4U
#define EZPROT_OP_POP 5U
#define EZPROT_OP_SET_PREV_BLOCK 6U
#define EZPROT_OP_PHI_SELECT 7U
#define EZPROT_OP_SELECT 8U
#define EZPROT_OP_MERGE_VALUES 9U
#define EZPROT_OP_UNMERGE_VALUES 10U

#define EZPROT_OP_ALLOC 11U
#define EZPROT_OP_DALLOC 12U
#define EZPROT_OP_LOAD 13U
#define EZPROT_OP_STORE 14U
#define EZPROT_OP_PUSH_MEM 15U
#define EZPROT_OP_POP_MEM 16U
#define EZPROT_OP_MOV_ADDR 17U

#define EZPROT_OP_ADD 18U
#define EZPROT_OP_SUB 19U
#define EZPROT_OP_MUL 20U
#define EZPROT_OP_IMUL 21U
#define EZPROT_OP_DIV 22U
#define EZPROT_OP_IDIV 23U
#define EZPROT_OP_REM 24U
#define EZPROT_OP_IREM 25U
#define EZPROT_OP_UADDO 26U
#define EZPROT_OP_UADDE 27U
#define EZPROT_OP_USUBO 28U
#define EZPROT_OP_USUBE 29U
#define EZPROT_OP_UMULH 30U
#define EZPROT_OP_SMULH 31U

#define EZPROT_OP_FADD 32U
#define EZPROT_OP_FSUB 33U
#define EZPROT_OP_FMUL 34U
#define EZPROT_OP_FDIV 35U

#define EZPROT_OP_AND 36U
#define EZPROT_OP_OR 37U
#define EZPROT_OP_XOR 38U
#define EZPROT_OP_NOT 39U
#define EZPROT_OP_SHL 40U
#define EZPROT_OP_SHR 41U
#define EZPROT_OP_SAR 42U

#define EZPROT_OP_CMP_EQ 43U
#define EZPROT_OP_CMP_NE 44U
#define EZPROT_OP_CMP_SLT 45U
#define EZPROT_OP_CMP_SLE 46U
#define EZPROT_OP_CMP_SGT 47U
#define EZPROT_OP_CMP_SGE 48U
#define EZPROT_OP_CMP_ULT 49U
#define EZPROT_OP_CMP_ULE 50U
#define EZPROT_OP_CMP_UGT 51U
#define EZPROT_OP_CMP_UGE 52U
#define EZPROT_OP_FCMP 53U

#define EZPROT_OP_JUMP 54U
#define EZPROT_OP_JUMP_IF_ZERO 55U
#define EZPROT_OP_JUMP_IF_NON_ZERO 56U
#define EZPROT_OP_CALL_NATIVE 57U
#define EZPROT_OP_RET 58U
#define EZPROT_OP_TRY_ENTER 59U
#define EZPROT_OP_TRY_LEAVE 60U
#define EZPROT_OP_CATCH_LAND 61U
#define EZPROT_OP_THROW_EXC 62U

#define EZPROT_OP_TRUNC 63U
#define EZPROT_OP_ZEXT 64U
#define EZPROT_OP_SEXT 65U
#define EZPROT_OP_FPEXT 66U
#define EZPROT_OP_FPTRUNC 67U
#define EZPROT_OP_SITOFP 68U
#define EZPROT_OP_FPTOSI 69U
#define EZPROT_OP_BITCAST 70U

#define EZPROT_OP_SYSCALL 71U
#define EZPROT_OP_HALT 72U
#define EZPROT_OP_CHECK_INTEGRITY 73U
#define EZPROT_OP_TRAP 74U
#define EZPROT_OP_VM_NESTED_CALL 75U

#define EZPROT_OP_UNMAPPED 0xFFU

/**
 * Self-contained descriptor for an embedded virtualized function (Hardened / Ultra profile).
 */
typedef struct EzProtVmModule
{
    const uint8_t *bytecode;
    size_t bytecode_len;
    uint64_t rolling_key_seed;
    uint32_t expected_crc32c;
    uint32_t param_count;
    uint32_t local_slot_count;
    const uint8_t *decode_table; /* 256-entry table: byte opcode -> EZPROT_OP_* (or 0xFF). */
    const void *const *native_targets; /* Optional table of native function pointers for EZPROT_OP_CALL_NATIVE. */
    size_t native_target_count;
    const struct EzProtVmModule *const *nested_modules; /* Optional nested VM modules for EZPROT_OP_VM_NESTED_CALL. */
    size_t nested_module_count;
} EzProtVmModule;

/**
 * Fixed-width 32-bit register-based bytecode descriptor for the Fast VM profile (REQ-VM-01).
 * Each instruction word is: [op:8][dst:8][src1:8][src2:8].
 */
typedef struct EzProtVmFastModule
{
    const uint32_t *insns;
    size_t insn_count;
    uint32_t param_count;
    uint32_t reg_count;
    const uint8_t *decode_table; /* 256-entry table: byte opcode -> EZPROT_OP_* (or 0xFF). */
} EzProtVmFastModule;

/**
 * Result returned by __ezprot_vm_execute.
 */
typedef struct EzProtVmExecResult
{
    uint64_t value;
    int status;
    uint32_t fault_pc;
} EzProtVmExecResult;

uint32_t __ezprot_crc32c(const uint8_t *data, size_t len);
uint64_t __ezprot_fnv1a64(const uint8_t *data, size_t len);
int __ezprot_verify_region(const uint8_t *data, size_t len, uint64_t expected_digest, uint32_t algo);

void __ezprot_apply_keystream(uint8_t *data, size_t len, uint64_t key_seed);
void __ezprot_decrypt_string(char *dst, const uint8_t *enc, size_t len, uint64_t key_seed);
void __ezprot_decrypt_string_poly(char *dst, const uint8_t *enc, size_t len, uint64_t key_seed, uint8_t cipher_id);
void __ezprot_decrypt_string_inplace(uint8_t *buf, size_t len, uint64_t seed, uint8_t cipher_id, uint8_t *decrypted_flag);
void __ezprot_wipe_buffer(volatile uint8_t *buf, size_t len);
void __ezprot_tamper_trap(uint32_t reason_code);
void __ezprot_sha256(const uint8_t *data, size_t len, uint8_t out_digest[32]);

EzProtVmExecResult __ezprot_vm_execute(const EzProtVmModule *mod, const uint64_t *args, size_t arg_count);
EzProtVmExecResult __ezprot_vm_execute_fast(const EzProtVmFastModule *mod, const uint64_t *args, size_t arg_count);
EzProtVmExecResult __ezprot_vm_execute_hardened(const EzProtVmModule *mod, const uint64_t *args, size_t arg_count);
uint64_t __ezprot_vm_invoke(const uint8_t *bytecode,
                            size_t bytecode_len,
                            uint64_t rolling_key_seed,
                            uint32_t expected_crc32c,
                            uint32_t param_count,
                            uint32_t local_slot_count,
                            const uint8_t *decode_table,
                            const uint64_t *args,
                            size_t arg_count);

#ifdef __cplusplus
}
#endif

#endif /* EZPROTECTOR_RUNTIME_H */
