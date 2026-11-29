#ifndef EZPACKER_X86_64_CODE_EMITTER_H
#define EZPACKER_X86_64_CODE_EMITTER_H

#include "EzTargetsX86_64Common.h"
#include "GenericCodeEmitter.h"
#include "BranchRelaxation/BranchRelaxer.h"
#include "Encoding/X86_64EncodingDesc.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Operand/MirOperands.h"
#include <functional>
#include <utility>
#include <vector>

namespace EzTargets::X86_64
{

/**
 * Resolves the declarative EncodingDesc for a target instruction descriptor.
 *
 * Supplied by the target descriptor (which owns the generated encoding table), so the
 * emitter stays independent from generated code and from EzTriple.
 */
using EncodingResolver = std::function<const EncodingDesc *(const MirTargetInstructionDesc *)>;

/**
 * Concrete x86-64 Machine Code Emitter implementing GenericCodeEmitter.
 * Encodes target-lowered machine instructions into binary sections by interpreting the
 * declarative EncodingDesc supplied for each instruction descriptor.
 */
class X86_64CodeEmitter : public GenericCodeEmitter
{
  public:
    X86_64CodeEmitter() = default;
    ~X86_64CodeEmitter() override = default;

    /**
     * Starts a function, creating and binding an entry label of the given name in .text.
     */
    void beginFunction(CodeEmitterContext *ctx, std::string_view name) override;

    /**
     * Starts a function described by a MIR function, remembering it for stack-frame
     * resolution and deriving the entry label name from it.
     */
    void beginFunction(CodeEmitterContext *ctx, MirFunction *func) override;

    /**
     * Materializes and binds the label identified by labelId at the current position.
     */
    void bindLabel(MirId labelId) override;

    /**
     * Ends the current function, flushing its labels and relocations to the context.
     */
    void endFunction(CodeEmitterContext *ctx) override;

    /**
     * Ends the current function and associates the flushed state with func.
     */
    void endFunction(CodeEmitterContext *ctx, MirFunction *func) override;

    /**
     * Encodes and emits a single lowered target instruction via the table-driven encoder.
     * Throws std::runtime_error when the instruction has no resolvable encoding.
     */
    void emitInst(const MirTargetInstructionDesc *desc, std::span<MirOperand *const> operands) override;

    /**
     * Installs the table-driven encoding resolver. Emission is skipped when no resolver
     * is installed or when it cannot resolve the instruction's encoding.
     */
    void setEncodingResolver(EncodingResolver resolver) { m_encodingResolver = std::move(resolver); }

    /// Returns the current BranchRelaxer item index when emitting inside a function.
    uint64_t getEmitMarker() const override;

    /// Translates a previously recorded BranchRelaxer item index to its post-relaxation offset.
    uint64_t resolveEmitMarker(uint64_t marker) const override;

  private:
    /**
     * Maps a physical register operand to its hardware encoding. The returned value is in
     * the x86-64 0..31 convention, where values >= 16 identify an FPR/XMM register.
     */
    uint8_t mapRegister(MirRegister *reg) const;

    /**
     * Resolves and emits an instruction via the table-driven encoder. Returns false when
     * no encoding is available, allowing the caller to bail out.
     */
    bool tryEmitTableDriven(const MirTargetInstructionDesc *desc, std::span<MirOperand *const> operands);

    /**
     * Converts EzMir operands into the target-neutral representation consumed by the
     * table-driven encoder, resolving stack slots and global references to memory.
     */
    bool buildResolvedOperands(const EncodingDesc &enc,
                               std::span<MirOperand *const> operands,
                               std::vector<ResolvedOperand> &resolved) const;

  private:
    struct PendingReloc
    {
        size_t m_itemIndex{ 0 };
        size_t m_offsetInItem{ 0 };
        MirReference *m_ref{ nullptr };
        TargetCodeRelocationType m_type{ TargetCodeRelocationType::PCRel32 };
    };

    CodeEmitterContext *m_ctx{ nullptr };  ///< Active emission context (labels/relocations/sections).
    MirFunction *m_currentFunc{ nullptr }; ///< Function currently being emitted, if any.
    EncodingResolver m_encodingResolver;   ///< Resolves instruction descriptors to encoding descriptors.
    BranchRelaxer m_relaxer;               ///< Buffers intra-function code for rel8/rel32 branch relaxation.
    std::vector<PendingReloc> m_pendingRelocs; ///< Relocations deferred until post-relaxation offsets are known.
    std::vector<std::pair<size_t, MirReference *>> m_branchRefs; ///< Block refs for relaxable branches (fallback if external).
    std::vector<uint64_t> m_finalItemOffsets; ///< Post-relaxation byte offsets per BranchRelaxer item.
    bool m_inFunction{ false };            ///< True between beginFunction() and endFunction().
};

} // namespace EzTargets::X86_64

#endif // EZPACKER_X86_64_CODE_EMITTER_H
