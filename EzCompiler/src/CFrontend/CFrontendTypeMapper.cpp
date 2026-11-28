#include "CFrontend/CFrontendTypeMapper.h"
#include "Type/MirType.h"
#include "Type/MirTypeTable.h"
#include "Block/MirBlock.h"
#include "Instruction/MirInstruction.h"
#include "chibicc.h"

#include <string>
#include <unordered_set>
#include <vector>

namespace EzCompiler::CFrontend
{

namespace
{

MirType *mapTypeImpl(MirTypeTable *tt, struct Type *ty, std::unordered_set<const Type *> &visited)
{
    if (!ty)
        return tt->i32();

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
                return tt->getPtr(mapTypeImpl(tt, ty->base, visited));
            return tt->getPtr(tt->_void());
        case TY_VLA:
            if (ty->base)
                return tt->getPtr(mapTypeImpl(tt, ty->base, visited));
            return tt->getPtr(tt->_void());
        case TY_ARRAY:
            if (ty->base)
            {
                size_t len = (ty->array_len > 0) ? static_cast<size_t>(ty->array_len)
                           : (ty->base->size > 0) ? static_cast<size_t>(ty->size / ty->base->size)
                           : static_cast<size_t>(ty->size);
                return tt->getArray(mapTypeImpl(tt, ty->base, visited), len > 0 ? len : 1);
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
                memberTypes.push_back(mapTypeImpl(tt, m->ty, visited));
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
            return tt->getStruct(memberTypes, memberOffsets, totalSize, align, name);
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
    return mapTypeImpl(tt, ty, visited);
}

bool isBlockTerminated(const MirBlock *block)
{
    if (!block || block->getInstrCount() == 0)
        return false;
    const MirInstruction *last = block->back();
    return last && bool(last->getFlags() & MirInstructionFlags::IsTerminator);
}

} // namespace EzCompiler::CFrontend
