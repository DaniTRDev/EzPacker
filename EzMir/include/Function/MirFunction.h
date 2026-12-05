#ifndef EZMIR_MIR_FUNCTION_H
#define EZMIR_MIR_FUNCTION_H

#include "EzMirCommon.h"
#include "MirFunctionRegisterInfo.h"
#include "HelperClasses/IntrusiveLinkedList.h"
#include <unordered_map>

/**
 * Records the final register or stack spill assignment for a virtual register,
 * populated by MirRegisterAllocator for debug location generation.
 */
struct MirFunctionDebugLocation
{
    bool isSpill{ false };    ///< True if the virtual register was spilled to a stack slot.
    uint32_t physRegId{ 0 };  ///< Assigned hardware register ID (when isSpill is false).
    bool isFpr{ false };      ///< True if physRegId refers to a floating-point/vector register.
    size_t spillSlotId{ 0 };  ///< Assigned stack frame spill slot ID (when isSpill is true).
};

/**
 * Compiler pass analysis metrics collected during lowering and optimization pipelines.
 */
struct MirFunctionAnalysisData
{
    bool m_hasCalls{ false };         ///< Set by AbiLowererPass when the function contains call instructions.
    bool m_hasDynamicAllocs{ false }; ///< Set by RegisterAllocator or FrameLowererPass for dynamic stack allocations.
    bool m_isVariadic{ false };       ///< True if function accepts variadic arguments.
    size_t m_vaAreaStackObjId{ static_cast<size_t>(-1) }; ///< StackFrameObject ID for chibicc's 136-byte `__va_area__`.
    uint32_t m_vaFixedGpCount{ 0 };   ///< Number of fixed GP arg registers consumed before `...`.
    uint32_t m_vaFixedFpCount{ 0 };   ///< Number of fixed FP arg registers consumed before `...`.
    size_t m_vaOverflowOffset{ 16 };  ///< Byte offset from FP (`rbp`) to first variadic stack arg.
    size_t m_maxOutgoingArgBytes{ 0 }; ///< Maximum bytes required for outgoing stack arguments across calls in this function.

    size_t m_calleeSavedAreaSize = 0; ///< Total size (in bytes) occupied by pushed callee-saved registers (set by FrameLowererPass).
    size_t m_totalFrameSize = 0;      ///< Total aligned stack payload size allocated during the prologue (set by FrameLowererPass).
    size_t m_prologueInstCount{ 0 };  ///< Number of machine instructions emitted in the function prologue (set by FrameLowererPass).

    /// Final register/spill location per virtual register ID for debug variable tracking.
    std::unordered_map<MirId, MirFunctionDebugLocation> m_vregToLocation;

    /// Maps post-SSA renamed virtual register IDs back to their pre-SSA root virtual register ID.
    std::unordered_map<MirId, MirId> m_ssaToRootVreg;
};

/**
 * Mid-level intermediate representation for a function definition.
 * Owns the CFG of MirBlock nodes (intrusively linked), incoming virtual register parameters,
 * stack frame layout (MirFunctionStackFrame), and target calling convention descriptor.
 */
class MirFunction
{
  public:
    friend class IntrusiveLinkedList<MirFunction>;
    friend class MirBlockBuilder;
    friend class MirFunctionBuilder;

    /**
     * Constructs a MIR function instance with arena memory resource and initializes its CFG entry block.
     */
    MirFunction(class CallingConvDesc *callingConv,
                class MirFunctionStackFrame *stackFrame,
                class MirType *returnType,
                class MirType *type,
                MirId id,
                class SourceReference *sourceRef,
                std::pmr::string name,
                std::pmr::memory_resource *alloc,
                MirLinkage linkage = MirLinkage::External);

    /**
     * Returns the symbol linkage and visibility specification for this function.
     */
    MirLinkage getLinkage() const;

    /**
     * Sets the symbol linkage and visibility specification for this function.
     */
    void setLinkage(MirLinkage linkage);

    /**
     * Checks if this function is an external declaration without a body (has 0 basic blocks).
     */
    bool isDeclaration() const;

    /**
     * Checks if this function is a definition with a body (has 1 or more basic blocks).
     */
    bool isDefinition() const;

    /**
     * Returns the target calling convention descriptor for this function.
     */
    class CallingConvDesc *getCallingConv() const;

    /**
     * Sets the target calling convention descriptor for this function.
     */
    void setCallingConv(class CallingConvDesc *callingConv);

    /**
     * Returns an inmutable reference to the intrusive linked list of basic blocks comprising this function.
     */
    const IntrusiveLinkedList<class MirBlock> &getBlocks() const;

    /**
     * Returns an iterator to the entry block of the function.
     */
    IntrusiveLinkedList<class MirBlock>::const_iterator begin() const;

    /**
     * Returns an end iterator past the last block of the function.
     */
    IntrusiveLinkedList<class MirBlock>::const_iterator end() const;

    /**
     * Retrieves a basic block by its numeric MirId. Returns nullptr if not found in this function.
     */
    class MirBlock *getBlock(size_t id) const;

    /**
     * Returns the designated CFG entry basic block.
     */
    class MirBlock *getEntryPoint() const;

    /**
     * Returns the preceding function in the module function list.
     */
    MirFunction *getPrev() const;

    /**
     * Returns the subsequent function in the module function list.
     */
    MirFunction *getNext() const;

    /**
     * Returns a pointer to mutable pass analysis metadata.
     */
    MirFunctionAnalysisData *getAnalysisData();

    /**
     * Returns the register info holder for this function.
     */
    MirFunctionRegisterInfo *getRegisterInfo();

    /**
     * Returns the stack frame layout descriptor for this function.
     */
    class MirFunctionStackFrame *getStackFrame() const;

    /**
     * Returns the return MirType of this function.
     */
    class MirType *getReturnType() const;

    /**
     * Returns the composite function signature MirType.
     */
    class MirType *getType() const;

    /**
     * Returns the unique MIR ID assigned to this function.
     */
    MirId getId() const;

    /**
     * Allocates a deterministic per-function MirId partitioned by this function's ID:
     * (uint64_t(m_id) << 32) | localCounter++.
     */
    MirId allocateLocalId();

    /**
     * Rebinds per-function PMR containers to a worker's arena so concurrent passes
     * never allocate from the shared module session arena.
     */
    void rebindWorkerArena(std::pmr::memory_resource *arena);

    /**
     * Returns the total number of basic blocks in this function.
     */
    size_t getBlockCount() const;

    /**
     * Returns the number of formal parameters accepted by this function.
     */
    size_t getParamCount() const;

    /**
     * Returns the SourceReference span representing the function definition in source code.
     */
    class SourceReference *getSourceRef() const;

    /**
     * Returns the inmutable list of incoming virtual/physical parameter registers.
     */
    const std::pmr::list<class MirRegister *> &getParameters() const;

    /**
     * Returns the collection of callee-saved registers modified in this function body.
     */
    const std::pmr::vector<class MirRegisterRef> &getUsedCalleeSavedRegs() const;

    /**
     * Returns the symbol name of this function.
     */
    const std::pmr::string &getName() const;

  private:
    /**
     * Appends a basic block to the end of the function's block chain. Returns false if already inserted.
     */
    bool appendBlock(MirBlock *block);

    /**
     * Updates the entry basic block pointer without inserting it into the block list.
     */
    void setEntryPoint(MirBlock *entryPoint);

    /**
     * Links the subsequent function in the intrusive module chain.
     */
    void setNext(MirFunction *next);

    /**
     * Links the preceding function in the intrusive module chain.
     */
    void setPrev(MirFunction *prev);

  private:
    class CallingConvDesc *m_callingConv;      // ABI rules for this function.
    class MirBlock *m_entryPoint;              // First block executed on entry, or nullptr before building.
    MirFunction *m_next{ nullptr };            // Next function in the owning intrusive module list.
    MirFunction *m_prev{ nullptr };            // Previous function in the owning intrusive module list.
    MirFunctionAnalysisData m_analysisData;    // Pass-produced metrics (calls, frame sizes, etc.).
    MirFunctionRegisterInfo m_regInfo;         // SSA def/use tracking for this function's registers.
    class MirFunctionStackFrame *m_stackFrame; // Stack frame layout owned by this function.
    class MirType *m_returnType;               // Declared return type.
    class MirType *m_type;                     // Composite signature type of the function.
    MirId m_id;                                // Unique MIR identifier.
    uint32_t m_nextLocalId{ 1 };               // Deterministic per-function ID counter.
    class SourceReference *m_sourceRef;        // Source location of the definition.

    IntrusiveLinkedList<class MirBlock> m_blocks;            // CFG blocks in layout order.
    std::pmr::list<class MirRegister *> m_parameters;        // Incoming parameter registers, in declaration order.
    std::pmr::map<MirId, class MirBlock *> m_blockIdToBlock; // Block lookup by ID.

    std::pmr::string m_name; // Function symbol name.
    MirLinkage m_linkage{ MirLinkage::External }; // Symbol linkage visibility.

    // Set filled by MirRegisterAllocatorPass that contains which callee-saved registers were consume by this function.
    std::pmr::vector<class MirRegisterRef> m_usedCalleeSavedRegs;
};

#endif // EZMIR_MIR_FUNCTION_H
