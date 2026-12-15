#ifndef EZTRIPLE_MIR_INSTRUCTION_SELECTOR_H
#define EZTRIPLE_MIR_INSTRUCTION_SELECTOR_H

#include "Instruction/MirInstructionSet.h"
#include "InstructionSelector/MirAddressingModeMatcher.h"
#include <list>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

class MirBlock;
class MirBuilderContext;
class MirFunction;
class MirInstruction;
class MirRegisterClass;
class TargetDesc;
class MirOperand;

/**
 * Abstract interface for target instruction selection.
 * Synthesized target selectors implement pattern matching decision trees to replace generic MIR instructions
 * with hardware instructions and register class constraints.
 */
class MirInstructionSelector
{
  public:
    explicit MirInstructionSelector(TargetDesc *targetDesc = nullptr) : m_targetDesc(targetDesc) {}
    virtual ~MirInstructionSelector() = default;

    /// Returns the target descriptor currently bound to this selector.
    TargetDesc *getTargetDesc() const noexcept { return m_targetDesc; }

    /// Rebinds the selector to a different target descriptor.
    void setTargetDesc(TargetDesc *targetDesc) noexcept
    {
        m_targetDesc = targetDesc;
        m_classLookupBuilt = false;
    }

    /**
     * Selects and replaces a generic instruction with target hardware instructions.
     * Active builder context.
     * Instruction to select and replace.
     * True if the instruction was recognized and successfully transformed.
     */
    virtual bool select(MirBuilderContext *ctx, MirInstruction *inst) = 0;

    /**
     * Queries whether an integer immediate `value` can be encoded directly in operand slot `operandIndex`
     * of generic MIR opcode `op` operating at `bitWidth` bits without extra materialization.
     * Auto-generated from target `.isf` selection patterns by CppInstructionSelectorGenerator.
     */
    virtual bool isLegalImmediate(MirInstructionOpCode /*op*/,
                                  size_t /*operandIndex*/,
                                  int64_t /*value*/,
                                  size_t /*bitWidth*/) const
    {
        return false;
    }

    /**
     * Runs instruction selection across all blocks in a function.
     */
    virtual bool selectFunction(MirBuilderContext *ctx, MirFunction *func);

    /**
     * Runs instruction selection across all instructions in a basic block using Bottom-Up Maximal Munch.
     */
    virtual bool selectBlock(MirBuilderContext *ctx, MirBlock *block);

    /**
     * Automatically assigns target register classes to virtual register operands according to
     * MirTargetInstructionDesc specifications.
     */
    void assignRegisterClasses(MirInstruction *inst);

    /**
     * Attempts to fold an address computation tree into a hardware addressing mode using the target's matcher.
     */
    bool foldAddressingMode(MirBuilderContext *ctx,
                            MirOperand *addrOp,
                            MatchedAddressingMode &outMode,
                            MirInstruction *rootInst = nullptr);

    /**
     * Erases folded child instructions from their parent basic block.
     */
    void eraseFoldedInstructions(const std::vector<MirInstruction *> &folded);

    /**
     * Checks if a virtual register has exactly one use in the owning function.
     */
    bool hasOneUse(class MirRegister *reg) const;

    /**
     * Checks if there are no memory stores, calls, or unmodeled side effects between two instructions.
     */
    bool noInterveningStore(MirInstruction *from, MirInstruction *to) const;

    /**
     * Returns the defining instruction for a virtual register in the active function.
     */
    MirInstruction *getDefiningInstruction(class MirRegister *reg) const;

    /**
     * Returns the defining instruction for a virtual register while explicitly supplying the
     * builder context, allowing lookups outside the selector's cached function state.
     */
    MirInstruction *getDefiningInstruction(MirBuilderContext *ctx, class MirRegister *reg) const;

    /**
     * Binds a per-worker addressing mode matcher overriding TargetDesc::getAddressingModeMatcher().
     */
    void setAddressingModeMatcher(class MirAddressingModeMatcher *matcher) noexcept
    {
        m_addressingModeMatcher = matcher;
    }

  protected:
    /**
     * Looks up a target register class by name, building a bank/class cache on first use.
     * @return The matching class, or nullptr when the target has no such class.
     */
    MirRegisterClass *findClass(std::string_view name);

    /// Optional hook notified when selectBlock() folds addressing-mode instructions.
    virtual void onAddressingModeFolded(size_t /*foldedCount*/) {}

    /// Resolves the active addressing-mode matcher (per-worker override, TargetDesc singleton, or owned).
    MirAddressingModeMatcher *resolveAddressingModeMatcher();

    /// Transfers ownership of an addressing-mode matcher to this selector and activates it.
    void setOwnedAddressingModeMatcher(std::unique_ptr<MirAddressingModeMatcher> matcher) noexcept
    {
        m_ownedMatcher = std::move(matcher);
        m_addressingModeMatcher = m_ownedMatcher.get();
    }

    TargetDesc *m_targetDesc{ nullptr };       ///< Target the selector is generating code for.
    MirBlock *m_currentBlock{ nullptr };       ///< Block currently being visited.
    MirFunction *m_currentFunction{ nullptr }; ///< Function currently being visited.

  private:
    std::unordered_map<std::string_view, MirRegisterClass *> m_classLookup; ///< Cached class-name lookup.
    bool m_classLookupBuilt{ false };                                       ///< Whether the cache was built.
    class MirAddressingModeMatcher *m_addressingModeMatcher{ nullptr };     ///< Optional per-worker matcher override.
    std::unique_ptr<MirAddressingModeMatcher> m_ownedMatcher;               ///< Lazily created fallback matcher.
};

#endif // EZTRIPLE_MIR_INSTRUCTION_SELECTOR_H
