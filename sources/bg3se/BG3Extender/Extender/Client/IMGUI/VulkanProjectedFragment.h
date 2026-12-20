#pragma once

#include <Extender/Client/IMGUI/VulkanClipSpirv.h>
#include <bit>

namespace bg3se::vulkan_projected_fragment
{
using vulkan_clip_spirv::detail::Words;
using vulkan_clip_spirv::detail::View;

namespace detail
{
namespace spirv = ::bg3se::vulkan_clip_spirv::detail;

enum OpCode : uint16_t {
    ExecutionMode = 16, TypeVoid = 19, TypeBool = 20, TypeRuntimeArray = 29,
    TypeFunction = 33, FalseConstant = 42, FunctionCall = 57, VectorElement = 77,
    Component = 81, FloatToUint = 109, UintToFloat = 112, Bitcast = 124,
    IAdd = 128, FAdd = 129, ISub = 130, FSub = 131, IMul = 132, FMul = 133,
    UDiv = 134, FDiv = 136, UMod = 137, Or = 166, And = 167, Not = 168,
    Select = 169, ULess = 176, FLess = 184, FGreater = 186, FLessEqual = 188,
    FGreaterEqual = 190, Phi = 245, LoopMerge = 246, SelectionMerge = 247,
    Label = 248, Branch = 249, BranchConditional = 250, Kill = 252
};

enum : uint32_t {
    Fragment = 4, Input = 1, StorageBuffer = 12, BufferBlock = 3,
    NonWritable = 24, Location = 30, OriginUpperLeft = 7, EarlyFragmentTests = 9
};

inline void Write(Words& words, uint16_t op, std::initializer_list<uint32_t> operands)
{
    spirv::Emit(words, static_cast<spirv::Op>(op), operands);
}

struct Guard
{
    spirv::Module& Code;
    Words FunctionCode;
    uint32_t InputId{}, BufferId{}, FunctionId{}, VoidType{};

    uint32_t Add(uint16_t opcode, uint32_t type, std::initializer_list<uint32_t> ids)
    {
        auto id = Code.Id();
        FunctionCode.push_back((static_cast<uint32_t>(ids.size() + 3) << 16) | opcode);
        FunctionCode.push_back(type);
        FunctionCode.push_back(id);
        FunctionCode.insert(FunctionCode.end(), ids.begin(), ids.end());
        return id;
    }

    uint32_t ConstantId(uint32_t type, uint32_t bits)
    {
        auto id = Code.Id();
        Write(Code.Types, spirv::Constant, {type, id, bits});
        return id;
    }

    void BuildConvex(uint32_t location, uint32_t set, uint32_t binding)
    {
        auto type = [&](uint16_t op, std::initializer_list<uint32_t> ids) {
            return Code.GetType(static_cast<spirv::Op>(op), ids);
        };
        VoidType = type(TypeVoid, {});
        auto functionType = type(TypeFunction, {VoidType});
        auto boolean = type(TypeBool, {});
        auto scalar = type(spirv::TypeFloat, {32});
        auto uintType = type(spirv::TypeInt, {32, 0});
        auto vec4 = type(spirv::TypeVector, {scalar, 4});
        auto inputPointer = type(spirv::TypePointer, {Input, vec4});
        auto rowPointer = type(spirv::TypePointer, {spirv::Uniform, vec4});
        std::array<uint32_t, 8> indices{};
        for (uint32_t i = 0; i < indices.size(); ++i) indices[i] = ConstantId(uintType, i);
        auto zero = ConstantId(scalar, 0);
        auto length = ConstantId(uintType, static_cast<uint32_t>(indices.size()));
        auto array = Code.Id();
        auto structure = Code.Id();
        Write(Code.Types, spirv::TypeArray, {array, vec4, length});
        Write(Code.Types, spirv::TypeStruct, {structure, array});
        auto bufferPointer = type(spirv::TypePointer, {spirv::Uniform, structure});
        InputId = Code.Id();
        BufferId = Code.Id();
        FunctionId = Code.Id();
        Write(Code.Types, spirv::Variable, {inputPointer, InputId, Input});
        Write(Code.Types, spirv::Variable, {bufferPointer, BufferId, spirv::Uniform});
        Write(Code.Annotations, spirv::Decorate, {InputId, Location, location});
        Write(Code.Annotations, spirv::Decorate, {array, spirv::ArrayStride, 16});
        Write(Code.Annotations, spirv::Decorate, {structure, spirv::Block});
        Write(Code.Annotations, spirv::MemberDecorate, {structure, 0, spirv::Offset, 0});
        Write(Code.Annotations, spirv::Decorate, {BufferId, spirv::DescriptorSet, set});
        Write(Code.Annotations, spirv::Decorate, {BufferId, spirv::Binding, binding});

        auto entry = Code.Id(), kill = Code.Id(), done = Code.Id();
        auto emit = [&](uint16_t op, std::initializer_list<uint32_t> ids) { Write(FunctionCode, op, ids); };
        emit(spirv::Function, {VoidType, FunctionId, 0, functionType});
        emit(Label, {entry});
        auto point = Add(spirv::Load, vec4, {InputId});
        uint32_t inside{};
        for (auto index : indices) {
            auto pointer = Add(spirv::AccessChain, rowPointer, {BufferId, indices[0], index});
            auto plane = Add(spirv::Load, vec4, {pointer});
            auto distance = Add(spirv::Dot, scalar, {plane, point});
            auto positive = Add(FGreaterEqual, boolean, {distance, zero});
            inside = inside ? Add(And, boolean, {inside, positive}) : positive;
        }
        emit(SelectionMerge, {done, 0});
        emit(BranchConditional, {inside, kill, done});
        emit(Label, {kill});
        emit(Kill, {});
        emit(Label, {done});
        emit(spirv::Return, {});
        emit(spirv::FunctionEnd, {});
    }

    void Build(uint32_t location, uint32_t set, uint32_t binding, uint32_t version)
    {
        auto type = [&](uint16_t op, std::initializer_list<uint32_t> ids) {
            return Code.GetType(static_cast<spirv::Op>(op), ids);
        };
        auto storage = version >= 0x00010300 ? StorageBuffer : static_cast<uint32_t>(spirv::Uniform);
        VoidType = type(TypeVoid, {});
        auto functionType = type(TypeFunction, {VoidType});
        auto boolean = type(TypeBool, {});
        auto scalar = type(spirv::TypeFloat, {32});
        auto uintType = type(spirv::TypeInt, {32, 0});
        auto vec4 = type(spirv::TypeVector, {scalar, 4});
        auto uvec4 = type(spirv::TypeVector, {uintType, 4});
        auto inputPointer = type(spirv::TypePointer, {Input, vec4});
        auto wordPointer = type(spirv::TypePointer, {storage, uvec4});
        auto array = Code.Id();
        auto structure = Code.Id();
        Write(Code.Types, TypeRuntimeArray, {array, uvec4});
        Write(Code.Types, spirv::TypeStruct, {structure, array});
        auto bufferPointer = type(spirv::TypePointer, {storage, structure});
        InputId = Code.Id();
        BufferId = Code.Id();
        FunctionId = Code.Id();
        Write(Code.Types, spirv::Variable, {inputPointer, InputId, Input});
        Write(Code.Types, spirv::Variable, {bufferPointer, BufferId, storage});
        Write(Code.Annotations, spirv::Decorate, {InputId, Location, location});
        Write(Code.Annotations, spirv::Decorate, {array, spirv::ArrayStride, 16});
        auto blockDecoration = storage == StorageBuffer ? static_cast<uint32_t>(spirv::Block) : BufferBlock;
        Write(Code.Annotations, spirv::Decorate, {structure, blockDecoration});
        Write(Code.Annotations, spirv::MemberDecorate, {structure, 0, spirv::Offset, 0});
        Write(Code.Annotations, spirv::MemberDecorate, {structure, 0, NonWritable});
        Write(Code.Annotations, spirv::Decorate, {BufferId, spirv::DescriptorSet, set});
        Write(Code.Annotations, spirv::Decorate, {BufferId, spirv::Binding, binding});

        auto zero = ConstantId(uintType, 0);
        auto one = ConstantId(uintType, 1);
        auto two = ConstantId(uintType, 2);
        auto three = ConstantId(uintType, 3);
        auto four = ConstantId(uintType, 4);
        auto falseId = Code.Id();
        Write(Code.Types, FalseConstant, {boolean, falseId});
        auto epsilon = ConstantId(scalar, std::bit_cast<uint32_t>(-1e-6f));
        auto minimumW = ConstantId(scalar, std::bit_cast<uint32_t>(1e-10f));
        auto negativeMinimumW = ConstantId(scalar, std::bit_cast<uint32_t>(-1e-10f));

        auto emit = [&](uint16_t op, std::initializer_list<uint32_t> ids) { Write(FunctionCode, op, ids); };
        auto integer = [&](uint16_t op, uint32_t a, uint32_t b) { return Add(op, uintType, {a, b}); };
        auto real = [&](uint16_t op, uint32_t a, uint32_t b) { return Add(op, scalar, {a, b}); };
        auto test = [&](uint16_t op, uint32_t a, uint32_t b) { return Add(op, boolean, {a, b}); };
        auto component = [&](uint32_t elementType, uint32_t value, uint32_t i) {
            return Add(Component, elementType, {value, i});
        };
        auto word = [&](uint32_t offset) {
            auto address = Add(spirv::AccessChain, wordPointer, {BufferId, zero, offset});
            return Add(spirv::Load, uvec4, {address});
        };
        auto point = [&](uint32_t id) {
            auto value = Add(Bitcast, vec4, {word(id)});
            return std::array{component(scalar, value, 0), component(scalar, value, 1), component(scalar, value, 2)};
        };
        auto edge = [&](auto const& a, auto const& b, auto const& p) {
            auto dx = real(FSub, b[0], a[0]);
            auto dy = real(FSub, b[1], a[1]);
            auto px = real(FSub, p[0], a[0]);
            auto py = real(FSub, p[1], a[1]);
            return real(FSub, real(FMul, dx, py), real(FMul, dy, px));
        };
        auto entry = Code.Id(), inside = Code.Id(), done = Code.Id();
        emit(spirv::Function, {VoidType, FunctionId, 0, functionType});
        emit(Label, {entry});
        auto homogeneous = Add(spirv::Load, vec4, {InputId});
        auto w = component(scalar, homogeneous, 3);
        std::array<uint32_t, 3> p{};
        for (uint32_t i = 0; i < p.size(); ++i) p[i] = real(FDiv, component(scalar, homogeneous, i), w);
        auto extent = Add(Bitcast, vec4, {word(one)});
        auto minX = component(scalar, extent, 0), minY = component(scalar, extent, 1);
        auto maxX = component(scalar, extent, 2), maxY = component(scalar, extent, 3);
        auto validX = test(And, test(FGreaterEqual, p[0], minX), test(FLessEqual, p[0], maxX));
        auto validY = test(And, test(FGreaterEqual, p[1], minY), test(FLessEqual, p[1], maxY));
        auto validW = test(Or, test(FGreater, w, minimumW), test(FLess, w, negativeMinimumW));
        auto valid = test(And, validW, test(And, validX, validY));
        emit(SelectionMerge, {done, 0});
        emit(BranchConditional, {valid, inside, done});
        emit(Label, {inside});
        auto layout = word(zero);
        auto width = component(uintType, layout, 0), height = component(uintType, layout, 1);
        auto referenceOffset = component(uintType, layout, 2), triangleOffset = component(uintType, layout, 3);
        auto tile = [&](uint32_t value, uint32_t minimum, uint32_t maximum, uint32_t count) {
            auto relative = real(FDiv, real(FSub, value, minimum), real(FSub, maximum, minimum));
            auto cell = Add(FloatToUint, uintType, {real(FMul, relative, Add(UintToFloat, scalar, {count}))});
            return Add(Select, uintType, {test(ULess, cell, count), cell, integer(ISub, count, one)});
        };
        auto tileIndex = integer(IAdd, integer(IMul, tile(p[1], minY, maxY, height), width),
            tile(p[0], minX, maxX, width));
        auto range = word(integer(IAdd, two, tileIndex));
        auto begin = component(uintType, range, 0), end = component(uintType, range, 1);

        // The vertex stage already subtracts the draw bias in homogeneous Z.
        auto nearest = Add(Bitcast, scalar, {component(uintType, range, 2)});
        auto empty = Add(Not, boolean, {test(ULess, begin, end)});
        auto knownVisible = test(Or, empty, test(FLess, p[2], nearest));
        auto evaluate = Code.Id(), tileDone = Code.Id();
        emit(SelectionMerge, {tileDone, 0});
        emit(BranchConditional, {knownVisible, tileDone, evaluate});
        emit(Label, {evaluate});
        auto loop = Code.Id(), body = Code.Id(), advance = Code.Id(), checked = Code.Id();
        auto index = Code.Id(), next = Code.Id(), covered = Code.Id(), nextCovered = Code.Id();
        auto visible = Code.Id(), nextVisible = Code.Id();
        emit(Branch, {loop});
        emit(Label, {loop});
        emit(Phi, {uintType, index, begin, evaluate, next, advance});
        emit(Phi, {boolean, covered, falseId, evaluate, nextCovered, advance});
        emit(Phi, {boolean, visible, falseId, evaluate, nextVisible, advance});
        auto more = test(And, test(ULess, index, end), Add(Not, boolean, {visible}));
        emit(LoopMerge, {checked, advance, 0});
        emit(BranchConditional, {more, body, checked});
        emit(Label, {body});
        auto refs = word(integer(IAdd, two, integer(IAdd, referenceOffset, integer(UDiv, index, four))));
        auto triangleIndex = Add(VectorElement, uintType, {refs, integer(UMod, index, four)});
        auto firstPoint = integer(IAdd, two, integer(IAdd, triangleOffset, integer(IMul, triangleIndex, three)));
        auto a = point(firstPoint), b = point(integer(IAdd, firstPoint, one)), c = point(integer(IAdd, firstPoint, two));
        auto area = edge(a, b, c);
        auto wa = real(FDiv, edge(b, c, p), area), wb = real(FDiv, edge(c, a, p), area);
        auto wc = real(FDiv, edge(a, b, p), area);
        auto insideTriangle = test(And, test(FGreaterEqual, wa, epsilon),
            test(And, test(FGreaterEqual, wb, epsilon), test(FGreaterEqual, wc, epsilon)));
        auto depth = real(FAdd, real(FAdd, real(FMul, wa, a[2]), real(FMul, wb, b[2])), real(FMul, wc, c[2]));
        auto inFront = test(And, insideTriangle, test(FLessEqual, p[2], depth));
        emit(Branch, {advance});
        emit(Label, {advance});
        emit(IAdd, {uintType, next, index, one});
        emit(Or, {boolean, nextCovered, covered, insideTriangle});
        emit(Or, {boolean, nextVisible, visible, inFront});
        emit(Branch, {loop});
        emit(Label, {checked});
        auto occluded = test(And, covered, Add(Not, boolean, {visible}));
        auto kill = Code.Id(), nonDiscarded = Code.Id();
        emit(SelectionMerge, {nonDiscarded, 0});
        emit(BranchConditional, {occluded, kill, nonDiscarded});
        emit(Label, {kill});
        emit(Kill, {});
        emit(Label, {nonDiscarded});
        emit(Branch, {tileDone});
        emit(Label, {tileDone});
        emit(Branch, {done});
        emit(Label, {done});
        emit(spirv::Return, {});
        emit(spirv::FunctionEnd, {});
    }
};
}

// Append a fragment tail to an existing SPIR-V material. The vertex stage
// supplies smooth homogeneous surface coordinates at the new location.
// The read-only storage descriptor is [layout, extent, PackedSurface.Data...].
inline Words PatchFragment(View code, uint32_t location, uint32_t set, uint32_t binding, bool convex = false)
{
    namespace spirv = detail::spirv;
    if (code.size() < 5 || code[0] != 0x07230203 || code[3] == 0 || code[3] > 0x100000) return {};
    size_t firstType = 0, firstFunction = 0, entryOffset = 0;
    uint32_t entryFunction = 0;
    bool earlyTests = false, nativeDiscard = false;
    std::vector<uint32_t> inputLocations, inputVariables, matchingSets, matchingBindings;
    for (size_t offset = 5; offset < code.size();) {
        auto size = code[offset] >> 16;
        if (!size || size > code.size() - offset) return {};
        auto ins = code.subspan(offset, size);
        auto op = ins[0] & 0xffff;
        if (op >= 19 && op <= 39 && !firstType) firstType = offset;
        if (op == spirv::Function && !firstFunction) firstFunction = offset;
        if (op == spirv::EntryPoint) {
            if (entryOffset || size < 4 || ins[1] != detail::Fragment) return {};
            entryOffset = offset;
            entryFunction = ins[2];
        }
        if (op == detail::ExecutionMode && size == 3 && ins[2] == detail::EarlyFragmentTests) earlyTests = true;
        if (op == detail::Kill || op == 4416 || op == 5380) nativeDiscard = true;
        // Side effects and grouped resource declarations are outside this patch.
        if (op == 74 || op == 75 || op == 99 || (op >= 228 && op <= 242)) return {};
        if (op == spirv::Decorate && size == 4) {
            if (ins[2] == detail::Location && ins[3] == location) inputLocations.push_back(ins[1]);
            if (ins[2] == spirv::DescriptorSet && ins[3] == set) matchingSets.push_back(ins[1]);
            if (ins[2] == spirv::Binding && ins[3] == binding) matchingBindings.push_back(ins[1]);
        }
        if (op == spirv::MemberDecorate && size == 5 && ins[3] == detail::Location && ins[4] == location) return {};
        if (op == spirv::Variable && size >= 4 && ins[3] == detail::Input) inputVariables.push_back(ins[2]);
        offset += size;
    }
    auto intersects = [](auto const& a, auto const& b) {
        return std::any_of(a.begin(), a.end(), [&](auto id) { return std::find(b.begin(), b.end(), id) != b.end(); });
    };
    if (!entryOffset || !firstType || !firstFunction || (earlyTests && nativeDiscard)
        || intersects(inputLocations, inputVariables) || intersects(matchingSets, matchingBindings)) return {};

    spirv::Module module{code, code[3]};
    detail::Guard guard{module};
    if (convex) guard.BuildConvex(location, set, binding);
    else guard.Build(location, set, binding, code[1]);
    Words result(code.begin(), code.begin() + 5);
    bool main = false, called = false;
    for (size_t offset = 5; offset < code.size();) {
        auto size = code[offset] >> 16;
        auto ins = code.subspan(offset, size);
        auto op = ins[0] & 0xffff;
        if (offset == firstType) spirv::Append(result, module.Annotations);
        if (offset == firstFunction) spirv::Append(result, module.Types);
        if (op == spirv::Function) main = size >= 3 && ins[2] == entryFunction;
        if (op == spirv::FunctionEnd) main = false;
        if (main && op == spirv::Return) {
            detail::Write(result, detail::FunctionCall, {guard.VoidType, module.Id(), guard.FunctionId});
            called = true;
        }
        if (offset == entryOffset) {
            auto allGlobals = code[1] >= 0x00010400;
            result.push_back(((size + 1u + allGlobals) << 16) | spirv::EntryPoint);
            spirv::Append(result, ins.subspan(1));
            result.push_back(guard.InputId);
            if (allGlobals) result.push_back(guard.BufferId);
        } else if (!(op == detail::ExecutionMode && size == 3 && ins[2] == detail::EarlyFragmentTests)) {
            spirv::Append(result, ins);
        }
        offset += size;
    }
    if (!called) return {};
    spirv::Append(result, guard.FunctionCode);
    result[3] = module.NextId;
    return result;
}

inline Words DepthFragment(uint32_t location, uint32_t set, uint32_t binding, bool convex = false)
{
    namespace spirv = detail::spirv;
    Words base{0x07230203, 0x00010000, 0, 5, 0};
    detail::Write(base, spirv::Capability, {1}); // Shader
    detail::Write(base, 14, {0, 1}); // Logical GLSL450
    detail::Write(base, spirv::EntryPoint, {detail::Fragment, 3, 0x6e69616d, 0});
    detail::Write(base, detail::ExecutionMode, {3, detail::OriginUpperLeft});
    detail::Write(base, detail::TypeVoid, {1});
    detail::Write(base, detail::TypeFunction, {2, 1});
    detail::Write(base, spirv::Function, {1, 3, 0, 2});
    detail::Write(base, detail::Label, {4});
    detail::Write(base, spirv::Return, {});
    detail::Write(base, spirv::FunctionEnd, {});
    return PatchFragment(base, location, set, binding, convex);
}
}
