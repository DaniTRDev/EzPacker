#include "CFrontend/CFrontendTypeMapper.h"
#include "Type/MirType.h"
#include "Type/MirTypeTable.h"
#include "Block/MirBlock.h"
#include "Instruction/MirInstruction.h"
#include "chibicc.h"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace EzCompiler::CFrontend
{

namespace
{

MirType *mapTypeImpl(MirTypeTable *tt,
                     struct Type *ty,
                     std::unordered_set<const Type *> &visited,
                     std::unordered_map<const Type *, MirType *> &memo)
{
    if (!ty)
        return tt->i32();

    if (auto it = memo.find(ty); it != memo.end())
        return it->second;

    switch (ty->kind)
    {
        case TY_VOID:
            return tt->_void();
        case TY_BOOL:
            return tt->i1();
        case TY_CHAR:
            return tt->i8();
        case TY_SHORT:
            return tt->i16();
        case TY_INT:
        case TY_ENUM:
            return tt->i32();
        case TY_LONG:
            return tt->i64();
        case TY_FLOAT:
            return tt->f32();
        case TY_DOUBLE:
        case TY_LDOUBLE:
            return tt->f64();
        case TY_PTR:
            if (ty->base)
            {
                // Avoid exponential traversal of mutually-recursive C struct pointer graphs
                // (e.g. SQLite's sqlite3/Parse/Vdbe/Expr/Select structs) when already inside
                // a struct/union definition: emit an opaque pointer to _void.
                if (!visited.empty() && (ty->base->kind == TY_STRUCT || ty->base->kind == TY_UNION))
                    return tt->getPtr(tt->_void());
                return tt->getPtr(mapTypeImpl(tt, ty->base, visited, memo));
            }
            return tt->getPtr(tt->_void());
        case TY_VLA:
            if (ty->base)
            {
                if (!visited.empty() && (ty->base->kind == TY_STRUCT || ty->base->kind == TY_UNION))
                    return tt->getPtr(tt->_void());
                return tt->getPtr(mapTypeImpl(tt, ty->base, visited, memo));
            }
            return tt->getPtr(tt->_void());
        case TY_ARRAY:
            if (ty->base)
            {
                size_t len = (ty->array_len > 0) ? static_cast<size_t>(ty->array_len)
                           : (ty->base->size > 0) ? static_cast<size_t>(ty->size / ty->base->size)
                           : static_cast<size_t>(ty->size);
                return tt->getArray(mapTypeImpl(tt, ty->base, visited, memo), len > 0 ? len : 1);
            }
            return tt->getArray(tt->i8(), ty->size > 0 ? static_cast<size_t>(ty->size) : 1);
        case TY_STRUCT:
        case TY_UNION:
        {
            if (visited.contains(ty))
            {
                // Break self-referential cycles (e.g. struct Node { struct Node *next; }; -> ptr to _void)
                return tt->_void();
            }

            visited.insert(ty);
            std::vector<MirType *> memberTypes;
            std::vector<size_t> memberOffsets;
            for (Member *m = ty->members; m; m = m->next)
            {
                memberTypes.push_back(mapTypeImpl(tt, m->ty, visited, memo));
                memberOffsets.push_back(m->offset >= 0 ? static_cast<size_t>(m->offset) : 0);
            }
            visited.erase(ty);

            std::string name;
            if (ty->tag_name && ty->tag_name->loc && ty->tag_name->len > 0)
            {
                name = (ty->kind == TY_UNION ? "union " : "struct ") +
                       std::string(ty->tag_name->loc, static_cast<size_t>(ty->tag_name->len));
            }
            size_t totalSize = ty->size > 0 ? static_cast<size_t>(ty->size) : 0;
            size_t align = ty->align > 0 ? static_cast<size_t>(ty->align) : 1;
            MirType *res = tt->getStruct(memberTypes, memberOffsets, totalSize, align, name);
            memo[ty] = res;
            return res;
        }
        default:
            if (ty->size <= 1)
                return tt->i8();
            if (ty->size <= 2)
                return tt->i16();
            if (ty->size <= 4)
                return tt->i32();
            if (ty->size <= 8)
                return tt->i64();
            return tt->getArray(tt->i8(), static_cast<size_t>(ty->size));
    }
}

} // namespace

MirType *mapType(MirTypeTable *tt, struct Type *ty)
{
    std::unordered_set<const Type *> visited;
    std::unordered_map<const Type *, MirType *> memo;
    return mapTypeImpl(tt, ty, visited, memo);
}

bool isBlockTerminated(const MirBlock *block)
{
    if (!block || block->getInstrCount() == 0)
        return false;
    const MirInstruction *last = block->back();
    return last && bool(last->getFlags() & MirInstructionFlags::IsTerminator);
}

} // namespace EzCompiler::CFrontend
