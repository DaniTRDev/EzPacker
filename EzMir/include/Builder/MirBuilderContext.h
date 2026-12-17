#ifndef EZMIR_MIR_BUILDER_CONTEXT_H
#define EZMIR_MIR_BUILDER_CONTEXT_H

#include "EzMirCommon.h"
#include "HelperClasses/IntrusiveLinkedList.h"

/**
 * Central state and memory manager for MIR module construction.
 * Manages monotonic PMR arena resources, symbol and type lookup tables, ID generation,
 * and maintains collections of functions, global variables, basic blocks, and virtual registers.
 */
class MirBuilderContext
{
  public:
    /**
     * Constructs a MIR builder context with default calling convention, diagnostic collector, type table, and arena.
     */
    MirBuilderContext(class CallingConvDesc *defaultCallingConv,
                      class DiagnosticCollector *diagCollector,
                      class MirTypeTable *typeTable,
                      std::pmr::monotonic_buffer_resource *globalArena);
    ~MirBuilderContext();

    // Disable copy/move constructors to preserve safety across the arena resource references
    MirBuilderContext(const MirBuilderContext &) = delete;
    MirBuilderContext &operator=(const MirBuilderContext &) = delete;

    /**
     * Appends and registers a basic block into the context's lookup map. Returns false if already registered.
     */
    bool appendBlock(class MirBlock *block);

    /**
     * Appends and registers a function into the context's intrusive function list and lookup map.
     */
    bool appendFunction(class MirFunction *func);

    /**
     * Appends and registers a global variable into the context's global variable list.
     */
    bool appendGlobalVar(class MirGlobalVar *globalVar);

    /**
     * Registers a virtual register into the context's ID lookup table. Skips physical registers.
     */
    bool appendRegister(class MirRegister *reg);

    /**
     * Returns the default calling convention descriptor.
     */
    class CallingConvDesc *getDefaultCallingConvention() const;

    /**
     * Returns the diagnostic collector.
     */
    class DiagnosticCollector *getDiagCollector();

    /**
     * Returns the mutable intrusive list of functions built within this context.
     */
    IntrusiveLinkedList<class MirFunction> &getFunctions();

    /**
     * Retrieves a basic block by its unique MirId. Returns nullptr if not found.
     */
    class MirBlock *getBlockById(MirId id) const;

    /**
     * Retrieves a function by its unique MirId. Returns nullptr if not found.
     */
    class MirFunction *getFuncById(MirId id) const;

    /**
     * Retrieves a global variable by its unique MirId. Returns nullptr if not found.
     */
    class MirGlobalVar *getGVarById(MirId id) const;

    /**
     * Allocates and returns a new monotonically increasing MirId.
     * When a per-function worker scope is active, allocates from the active function's partitioned ID space.
     */
    MirId createId();

    /**
     * Allocates a deterministic MirId partitioned for the given function (or falls back to createId() if null).
     */
    MirId createId(class MirFunction *func);

    /**
     * Binds or clears the thread-local active MirFunction for per-function ID partitioning and lookups.
     */
    static void setActiveFunction(class MirFunction *func) noexcept;

    /**
     * Returns the thread-local active MirFunction, or nullptr if executing in module scope.
     */
    static class MirFunction *getActiveFunction() noexcept;

    /**
     * Binds or clears the thread-local worker PMR arena overriding getGlobalAllocator().
     */
    static void setWorkerArena(std::pmr::monotonic_buffer_resource *arena) noexcept;

    /**
     * Returns the thread-local worker PMR arena, or nullptr if no worker scope is active.
     */
    static std::pmr::monotonic_buffer_resource *getWorkerArena() noexcept;

    /**
     * Retrieves a virtual/physical register by its numeric ID. Returns nullptr if not found.
     */
    class MirRegister *getRegisterById(size_t id) const;

    /**
     * Returns the MirTypeTable associated with this context.
     */
    class MirTypeTable *getTypeTable();

    /**
     * Sets the default target calling convention descriptor for functions built in this context.
     */
    void setDefaultCallingConvention(class CallingConvDesc *defaultCallingConv);

    /**
     * Returns the monotonic buffer memory resource for arena allocations.
     */
    std::pmr::monotonic_buffer_resource *getGlobalAllocator();

    /**
     * Returns the mutable list of global variables registered in this context.
     */
    std::pmr::list<class MirGlobalVar *> &getGlobalVars();

    /**
     * Returns the optional module debug metadata, or nullptr if debug info is not enabled.
     */
    struct MirDebugMetadata *getDebugMetadata() const noexcept;

    /**
     * Returns the module debug metadata, lazily creating it if not yet allocated.
     */
    struct MirDebugMetadata *getOrCreateDebugMetadata();

    /**
     * Attaches a target transform info query provider for middle-end passes.
     * Passing nullptr reverts to DefaultMirTargetTransformInfo.
     */
    void setTargetTransformInfo(const class IMirTargetTransformInfo *tti) noexcept;

    /**
     * Returns the active target transform info provider (never null; falls back to DefaultMirTargetTransformInfo).
     */
    const class IMirTargetTransformInfo *getTargetTransformInfo() const noexcept;

  private:
    class CallingConvDesc *m_defaultCallingConv; // Default calling convention used when building functions.
    class DiagnosticCollector *m_diagCollector;  // Sink for errors/traces raised while building MIR.
    MirId m_currentId{ 0 };                      // Next ID to hand out; advanced by createId().
    class MirTypeTable *m_typeTable;             // Deduplicating table used to create/query MIR types.

    // Pools.
    std::pmr::monotonic_buffer_resource *m_globalResource;

    IntrusiveLinkedList<class MirFunction> m_functions; // Used to quickly iterate over defined functions.
    std::pmr::list<class MirGlobalVar *> m_globalVars;  // Used to quickly iterate over defined global variables.

    std::pmr::map<MirId, class MirBlock *> m_blockIdToBlock;          // Used to search for blocks.
    std::pmr::map<MirId, class MirFunction *> m_functionIdToFunc;     // Used to search for functions.
    std::pmr::map<MirId, class MirGlobalVar *> m_globalVarIdToGVar;   // Used to search for global variables.
    std::pmr::map<MirId, class MirRegister *> m_registerIdToRegister; // Used to search for registers.
    std::unique_ptr<struct MirDebugMetadata> m_debugMeta;             // Optional debug metadata sidecar.
    const class IMirTargetTransformInfo *m_tti{ nullptr };            // Optional target transform info hook.
};

/**
 * RAII guard binding a thread-local MirFunction and worker PMR arena for isolated per-function pass execution.
 */
class MirWorkerScope
{
  public:
    /**
     * Binds func and arena as the active thread-local function and worker arena for this scope.
     */
    MirWorkerScope(class MirFunction *func, std::pmr::monotonic_buffer_resource *arena) noexcept;

    /**
     * Restores the previous thread-local active function and worker arena.
     */
    ~MirWorkerScope() noexcept;

    MirWorkerScope(const MirWorkerScope &) = delete;
    MirWorkerScope &operator=(const MirWorkerScope &) = delete;

  private:
    class MirFunction *m_prevFunc;
    std::pmr::monotonic_buffer_resource *m_prevArena;
};

#endif // EZMIR_MIR_BUILDER_CONTEXT_H