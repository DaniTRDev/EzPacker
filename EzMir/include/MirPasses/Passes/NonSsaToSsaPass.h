#ifndef EZMIR_NON_SSA_TO_SSA_PASS_H
#define EZMIR_NON_SSA_TO_SSA_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Intermediate data structures computed during SSA reconstruction (dominance tree, dominance frontiers, def sites).
 */
struct NonSsaToSsaPassResult
{
    std::pmr::unordered_map<MirId, MirId> m_immDomTree;        // Block ID -> immediate dominator block ID.
    std::pmr::unordered_map<MirId, size_t> m_postOrderIndexes; // Block ID -> index in reverse post-order.

    // Virtual Register ID, Set of blocks that write to it (DEFs).
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirId>> m_defSites; // Register ID -> blocks defining it.
    std::pmr::unordered_set<MirId> m_nonLocalRegs;                             // Registers with upward-exposed uses (semi-pruned SSA).
    std::pmr::unordered_set<MirId> m_multiDefRegs;                             // Registers with >1 definition.
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirId>>
            m_domFrontier;                    // Block ID -> dominance frontier blocks.
    std::pmr::vector<MirId> m_postOrderNodes; // Blocks in computed post-order.

    /**
     * Allocates all analysis maps/vectors from the given arena.
     */
    NonSsaToSsaPassResult(std::pmr::memory_resource *alloc) :
        m_immDomTree(alloc),
        m_postOrderIndexes(alloc),
        m_defSites(alloc),
        m_nonLocalRegs(alloc),
        m_multiDefRegs(alloc),
        m_domFrontier(alloc),
        m_postOrderNodes(alloc)
    {
    }

    /**
     * Clears all per-function intermediate state before processing a new function.
     */
    void clear()
    {
        m_immDomTree.clear();
        m_postOrderIndexes.clear();
        m_defSites.clear();
        m_nonLocalRegs.clear();
        m_multiDefRegs.clear();
        m_domFrontier.clear();
        m_postOrderNodes.clear();
    }
};

/**
 * Transformation pass converting non-SSA intermediate representation into Static Single Assignment (SSA) form.
 * Implements Full Pruned SSA (Cytron et al. / Briggs-Cooper-Harvey-Simpson):
 * 1. Collects definition sites and upward-exposed (non-local) virtual registers per basic block.
 * 2. Computes reverse post-order, immediate dominator tree (Cooper-Harvey-Kennedy), and dominance frontiers.
 * 3. Computes dense bitset live-in sets over non-local registers via backward post-order dataflow.
 * 4. Places iterated phi-nodes at dominance frontiers only where each register is live-in.
 * 5. Renames variable definitions and uses via recursive dominator tree traversal.
 * 6. Iteratively prunes dead PHI chains whose destinations have zero remaining uses.
 */
class NonSsaToSsaPass : public IMirTransformPass
{
  public:
    /**
     * Constructs the SSA construction pass bound to the compilation context.
     */
    NonSsaToSsaPass(class MirBuilderContext *ctx);
    ~NonSsaToSsaPass() override = default;

    /**
     * Returns "NonSsaToSsaPass".
     */
    const char *getName() const override;

    /**
     * Returns MirPassIterationPlace::Function.
     */
    MirPassIterationPlace getIterationPlace() const override;

    /**
     * Executes the SSA transformation pipeline over the targeted function.
     */
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

    /**
     * Returns the computed SSA pass metrics and dominator tree data.
     */
    NonSsaToSsaPassResult *getResult();

    /**
     * Prints dominance frontiers and dominator tree information to diagnostics.
     */
    void printResult() override;

    /**
     * Clears internal dominator tree and renaming maps for reuse.
     */
    void reset() override;

  private:
    /**
     * Instantiates and inserts a phi-node instruction for the specified register.
     */
    MirInstruction *createPhiInstruction(MirInstructionBuilder *iBuilder, MirId regId, size_t numPredecessors);

    /**
     * Scans the function to collect all basic blocks containing definitions for each virtual register.
     */
    void buildVirtualRegDefPlaces(MirFunction *func);

    /**
     * Computes dominance frontiers where control flow paths merge.
     */
    void buildDominanceFrontier(CodeFlowResult *cfg, MirFunction *func, MirPassManager *passManager);

    /**
     * Computes the immediate dominator tree using the Cooper, Harvey, and Kennedy algorithm.
     */
    void buildImmDomTree(CodeFlowResult *cfg, MirFunction *func, MirPassManager *passManager);

    /**
     * Computes post-order traversal ordering and dense index mapping over CFG blocks.
     */
    void buildPostOrderIndexList(CodeFlowResult *cfg, MirFunction *func, MirPassManager *passManager);

    /**
     * Places phi-nodes at dominance frontiers of definition sites.
     */
    void insertPhiNodes(CodeFlowResult *cfg, MirFunction *func);

    /**
     * Renames variable uses and definitions via dominator tree search stack.
     */
    void renameVariables(CodeFlowResult *cfg, MirFunction *func);

  private:
    class MirBuilderContext *m_ctx;    // Context providing functions/instructions to transform.
    NonSsaToSsaPassResult m_result;    // Intermediate SSA construction data.
    std::pmr::memory_resource *m_resc; // Arena backing the result containers.
    bool m_hasMultiDef = false;
    bool m_hasUndefUse = false;
};

#endif // EZMIR_NON_SSA_TO_SSA_PASS_H
