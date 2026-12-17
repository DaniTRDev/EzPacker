#ifndef EZCOMPILER_CFRONTEND_EDGFUNCTIONLOWERER_H
#define EZCOMPILER_CFRONTEND_EDGFUNCTIONLOWERER_H

#include "CFrontend/EdgTypeMapper.h"
#include <string>
#include <unordered_map>

class MirBlock;
class MirBuilderContext;
class MirFunction;
class MirGlobalVar;
class MirOperand;
class MirRegister;
class MirType;

namespace EzCompiler
{
class DriverContext;
}

namespace edg
{
struct a_constant;
struct a_dynamic_init;
struct a_label;
struct a_routine;
struct a_scope;
struct a_source_file;
struct a_statement;
struct a_variable;
struct an_expr_node;
} // namespace edg

namespace EzCompiler::CFrontend
{

/**
 * Lowers a single EDG `a_routine` (with its `a_scope` body) into an EzMir `MirFunction`.
 */
class EdgFunctionLowerer
{
  public:
    EdgFunctionLowerer(DriverContext &driverCtx,
                       MirBuilderContext &mirCtx,
                       MirFunction *mirFunc,
                       edg::a_routine *routine,
                       edg::a_scope *bodyScope,
                       EdgTypeMapper &typeMapper,
                       const std::unordered_map<const edg::a_variable *, MirGlobalVar *> &globalVars,
                       const std::unordered_map<const edg::a_routine *, MirFunction *> &functions,
                       std::unordered_map<const edg::a_source_file *, size_t> *sourceFileIdCache = nullptr);

    bool lower();

    MirOperand *getLocalOperand(const edg::a_variable *var) const
    {
        auto it = m_locals.find(var);
        return it != m_locals.end() ? it->second : nullptr;
    }

    std::optional<uint32_t> getLocalStackObjId(const edg::a_variable *var) const
    {
        auto it = m_localStackObjIds.find(var);
        if (it != m_localStackObjIds.end())
        {
            return it->second;
        }
        return std::nullopt;
    }

    const std::unordered_map<const edg::a_variable *, MirOperand *> &getLocals() const { return m_locals; }

  private:
    MirBlock *createBlock(const std::string &hint = "");
    MirBlock *getOrCreateLabelBlock(const edg::a_label *lbl);
    MirOperand *getOrCreateLocalAlloca(const edg::a_variable *var);

    MirOperand *convertValue(MirOperand *val, MirType *fromTy, MirType *toTy, bool isSigned);
    MirOperand *toBool(MirOperand *val);

    void lowerStatement(const edg::a_statement *stmt);
    MirOperand *lowerExpr(const edg::an_expr_node *expr);
    MirOperand *lowerLvalue(const edg::an_expr_node *expr);
    MirOperand *lowerVaListAddr(const edg::an_expr_node *expr);
    MirOperand *lowerConstant(const edg::a_constant *con);
    MirOperand *lowerOperation(const edg::an_expr_node *expr);
    MirOperand *lowerComparisonI1(const edg::an_expr_node *expr);
    MirOperand *lowerCond(const edg::an_expr_node *expr);
    void lowerCondBranch(const edg::an_expr_node *expr, MirBlock *trueBB, MirBlock *falseBB);
    void lowerDynamicInit(const edg::a_dynamic_init *init);
    void patchLocalConstantAddresses(const edg::a_constant *c, MirOperand *basePtr, size_t baseOffset);

    DriverContext &m_driverCtx;
    MirBuilderContext &m_mirCtx;
    bool m_hadError = false;
    MirFunction *m_mirFunc = nullptr;
    edg::a_routine *m_routine = nullptr;
    edg::a_scope *m_bodyScope = nullptr;
    EdgTypeMapper &m_typeMapper;
    const std::unordered_map<const edg::a_variable *, MirGlobalVar *> &m_globalVars;
    const std::unordered_map<const edg::a_routine *, MirFunction *> &m_functions;

    MirBlock *m_entryBlock = nullptr;
    MirBlock *m_currentBlock = nullptr;
    MirOperand *m_vaAreaRef = nullptr;
    MirRegister *m_sretParam = nullptr;
    size_t m_sretSizeBytes = 0;
    std::unordered_map<const edg::a_variable *, MirOperand *> m_locals;
    std::unordered_map<const edg::a_variable *, uint32_t> m_localStackObjIds;
    std::unordered_map<const edg::a_variable *, edg::a_constant *> m_localStaticInits;
    std::unordered_map<const edg::a_label *, MirBlock *> m_labels;
    std::unordered_map<const edg::a_statement *, MirBlock *> m_switchCaseBlocks;
    std::unordered_map<const edg::an_expr_node *, MirOperand *> m_reusedValues;
    std::vector<MirBlock *> m_breakTargets;
    std::vector<MirBlock *> m_continueTargets;
    std::unordered_map<const edg::a_source_file *, size_t> m_localSourceFileIds;
    std::unordered_map<const edg::a_source_file *, size_t> *m_sourceFileIds = nullptr;
    uint32_t m_blockCounter = 0;
};

void serializeEdgStaticConstant(
        MirBuilderContext &mirCtx,
        EdgTypeMapper &typeMapper,
        const std::unordered_map<const edg::a_variable *, MirGlobalVar *> &globalVars,
        const std::unordered_map<const edg::a_routine *, MirFunction *> &functions,
        edg::a_constant *c,
        MirType *expectedTy,
        std::vector<uint8_t> &buf,
        MirGlobalVar *targetGv);

} // namespace EzCompiler::CFrontend

#endif // EZCOMPILER_CFRONTEND_EDGFUNCTIONLOWERER_H
