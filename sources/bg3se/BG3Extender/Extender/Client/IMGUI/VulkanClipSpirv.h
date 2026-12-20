#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace bg3se::vulkan_clip_spirv
{
namespace detail
{
// The core SPIR-V opcodes, enumerants and logical sections used by the patch.
enum Op : uint16_t {
    ExtInstImport = 11, ExtInst = 12, MemoryModel = 14, EntryPoint = 15, Capability = 17,
    TypeInt = 21, TypeFloat = 22, TypeVector = 23, TypeMatrix = 24,
    TypeArray = 28, TypeStruct = 30, TypePointer = 32, Constant = 43, Function = 54,
    FunctionEnd = 56, Variable = 59, Load = 61, Store = 62, AccessChain = 65,
    Decorate = 71, MemberDecorate = 72, CompositeConstruct = 80, ComponentExtract = 81,
    CompositeInsert = 82, FNegate = 127, FAdd = 129, VectorTimesScalar = 142,
    VectorTimesMatrix = 144, MatrixTimesVector = 145, Dot = 148, Label = 248, Return = 253
};
enum : uint32_t {
    Vertex = 0, Input = 1, Uniform = 2, Output = 3,
    Block = 2, ArrayStride = 6, BuiltIn = 11, Location = 30, Binding = 33, DescriptorSet = 34, Offset = 35,
    Position = 0
};

using Words = std::vector<uint32_t>;
using View = std::span<uint32_t const>;

inline void Emit(Words& out, Op op, std::initializer_list<uint32_t> operands)
{
    out.push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | op);
    out.insert(out.end(), operands);
}

inline void Append(Words& out, View words) { out.insert(out.end(), words.begin(), words.end()); }

struct Module
{
    View Code;
    uint32_t NextId;
    Words Types;
    Words Annotations;

    uint32_t Id() { return NextId++; }

    uint32_t GetType(Op op, std::initializer_list<uint32_t> operands)
    {
        for (auto words : {Code.subspan(5), View(Types)}) {
            while (!words.empty()) {
                auto size = words[0] >> 16;
                if ((words[0] & 0xffff) == op && size == operands.size() + 2
                    && std::equal(operands.begin(), operands.end(), words.begin() + 2)) return words[1];
                words = words.subspan(size);
            }
        }
        auto id = Id();
        Types.push_back((static_cast<uint32_t>(operands.size() + 2) << 16) | op);
        Types.push_back(id);
        Types.insert(Types.end(), operands);
        return id;
    }
};

// HLSL's Vulkan backend can flip the final Position.y after the camera
// projection. In that case undo that exact operation before unprojecting.
inline bool NegatesPositionY(View code, uint32_t position)
{
    std::vector<View> definitions(code[3]);
    bool found{};
    for (auto words = code.subspan(5); !words.empty();) {
        auto size = words[0] >> 16;
        auto op = words[0] & 0xffff;
        auto ins = words.first(size);
        if ((op == ComponentExtract || op == FNegate || op == CompositeInsert) && size >= 3 && ins[2] < definitions.size())
            definitions[ins[2]] = ins;
        if (op == Store && size >= 3 && ins[1] == position) {
            auto definition = [&](uint32_t id) -> View {
                return id < definitions.size() ? definitions[id] : View{};
            };
            auto insert = definition(ins[2]);
            if (insert.size() != 6 || (insert[0] & 0xffff) != CompositeInsert || insert[5] != 1) return false;
            auto negate = definition(insert[3]);
            if (negate.size() != 4 || (negate[0] & 0xffff) != FNegate) return false;
            auto extract = definition(negate[3]);
            if (extract.size() != 5 || (extract[0] & 0xffff) != ComponentExtract
                || extract[3] != insert[4] || extract[4] != insert[5]) return false;
            found = true;
        }
        words = words.subspan(size);
    }
    return found;
}

inline uint32_t CameraWorldOperand(View code, uint32_t position, uint32_t camera,
    uint32_t function, bool yNegated)
{
    if (!camera) return 0;
    std::vector<View> definitions(code[3]);
    auto definition = [&](uint32_t id, Op expected, size_t count) -> View {
        if (id >= definitions.size()) return {};
        auto ins = definitions[id];
        return ins.size() == count && (ins[0] & 0xffff) == expected ? ins : View{};
    };
    uint32_t world{};
    bool inside{};
    bool returned{};
    for (auto words = code.subspan(5); !words.empty();) {
        auto size = words[0] >> 16;
        auto op = words[0] & 0xffff;
        auto ins = words.first(size);
        if (op == TypePointer && size >= 2 && ins[1] < definitions.size())
            definitions[ins[1]] = ins;
        if ((op == Variable || op == Constant || op == Load || op == AccessChain
            || op == VectorTimesMatrix || op == CompositeInsert) && size >= 3 && ins[2] < definitions.size())
            definitions[ins[2]] = ins;
        if (op == Function) inside = size >= 3 && ins[2] == function;
        if (op == FunctionEnd && inside) break;
        if (inside && op == Label) world = 0;
        if (inside && op == Store && size == 3 && ins[1] == position) {
            auto value = ins[2];
            if (yNegated) {
                auto insert = definition(value, CompositeInsert, 6);
                if (insert.empty()) return 0;
                value = insert[4];
            }
            auto project = definition(value, VectorTimesMatrix, 5);
            if (project.empty()) return 0;
            auto matrix = definition(project[4], Load, 4);
            if (matrix.empty()) return 0;
            auto address = definition(matrix[3], AccessChain, 5);
            if (address.empty() || address[3] != camera) return 0;
            auto member = definition(address[4], Constant, 4);
            auto variable = definition(camera, Variable, 4);
            if (member.empty() || variable.empty()) return 0;
            auto pointer = definition(variable[1], TypePointer, 4);
            if (pointer.empty() || pointer[2] != Uniform) return 0;
            auto block = pointer[3];
            auto matches = [&](uint32_t decoration, uint32_t operand) {
                for (auto annotations = code.subspan(5); !annotations.empty();) {
                    auto length = annotations[0] >> 16;
                    if ((annotations[0] & 0xffff) == MemberDecorate
                        && length == (operand ? 5u : 4u) && annotations[1] == block
                        && annotations[2] == member[3] && annotations[3] == decoration
                        && (!operand || annotations[4] == operand)) return true;
                    annotations = annotations.subspan(length);
                }
                return false;
            };
            // A row-major load followed by a row-vector multiply is the
            // engine's projection of camera-relative world coordinates.
            if (!matches(Offset, 128) || !matches(4, 0) || !matches(7, 16)) return 0;
            world = project[3];
        }
        if (inside && op == Return) {
            if (returned || !world) return 0;
            returned = true;
        }
        words = words.subspan(size);
    }
    return returned ? world : 0;
}
}

// Export the actual homogeneous clip position or its projection into a
// surface frame. The original Position and other stage outputs are preserved.
inline std::vector<uint32_t> PatchVertex(std::span<uint32_t const> code, uint32_t set,
    uint32_t location, bool nativeCamera = false, bool* rasterYNegated = nullptr,
    bool passPosition = false, bool* directWorld = nullptr)
{
    using namespace detail;
    if (code.size() < 5 || code[0] != 0x07230203 || code[3] == 0 || code[3] > 0x100000) return {};

    size_t firstType = 0;
    size_t firstFunction = 0;
    size_t entryOffset = 0;
    size_t memoryModel = 0;
    uint32_t positionVariable = 0;
    uint32_t positionStruct = 0;
    uint32_t positionMember = 0;
    uint32_t positionPointer = 0;
    uint32_t entryFunction = 0;
    uint32_t glsl = 0;
    std::vector<uint32_t> cameraSets, cameraBindings, uniformVariables;

    for (size_t offset = 5; offset < code.size();) {
        auto size = code[offset] >> 16;
        if (size == 0 || size > code.size() - offset) return {};
        auto op = code[offset] & 0xffff;
        auto ins = code.subspan(offset, size);
        if (op >= 19 && op <= 39 && firstType == 0) firstType = offset;
        if (op == Function && firstFunction == 0) firstFunction = offset;
        if (op == MemoryModel) memoryModel = offset;
        if (op == ExtInstImport && size == 6 && ins[2] == 0x4c534c47 && ins[3] == 0x6474732e
            && ins[4] == 0x3035342e && ins[5] == 0) glsl = ins[1];
        if (op == EntryPoint) {
            if (entryOffset || size < 4 || ins[1] != Vertex) return {};
            entryOffset = offset;
            entryFunction = ins[2];
        }
        if (op == Decorate && size == 4 && ins[2] == BuiltIn) {
            if (ins[3] == Position) positionVariable = ins[1];
        }
        if (nativeCamera && op == Decorate && size == 4) {
            if (ins[2] == DescriptorSet && ins[3] == 0) cameraSets.push_back(ins[1]);
            if (ins[2] == Binding && ins[3] == 2) cameraBindings.push_back(ins[1]);
        }
        if (op == MemberDecorate && size == 5 && ins[3] == BuiltIn) {
            if (ins[4] == Position) {
                positionStruct = ins[1];
                positionMember = ins[2];
            }
        }
        if (op == TypePointer && size == 4 && ins[2] == Output && ins[3] == positionStruct)
            positionPointer = ins[1];
        if (op == Variable && size >= 4 && positionPointer && ins[1] == positionPointer && ins[3] == Output)
            positionVariable = ins[2];
        if (nativeCamera && op == Variable && size >= 4 && ins[3] == Uniform)
            uniformVariables.push_back(ins[2]);
        offset += size;
    }
    if (!positionVariable || !entryOffset || !firstType || !firstFunction || positionMember > 31) return {};
    auto cameraVariable = std::find_if(uniformVariables.begin(), uniformVariables.end(), [&](auto id) {
        return std::find(cameraSets.begin(), cameraSets.end(), id) != cameraSets.end()
            && std::find(cameraBindings.begin(), cameraBindings.end(), id) != cameraBindings.end();
    });
    if (nativeCamera && (!memoryModel || set == 0 || cameraVariable == uniformVariables.end())) return {};

    Module module{code, code[3]};
    auto yNegated = !positionPointer && NegatesPositionY(code, positionVariable);
    if (rasterYNegated) *rasterYNegated = yNegated;
    auto worldOperand = nativeCamera && !positionPointer
        ? CameraWorldOperand(code, positionVariable, *cameraVariable, entryFunction, yNegated) : 0;
    if (directWorld) *directWorld = worldOperand != 0;
    auto importGlsl = nativeCamera && !worldOperand && glsl == 0;
    if (importGlsl) glsl = module.Id();
    auto scalar = module.GetType(TypeFloat, {32});
    auto vector = module.GetType(TypeVector, {scalar, 4});
    auto uintType = module.GetType(TypeInt, {32, 0});
    std::array<uint32_t, 15> indices{};
    uint32_t indexCount = nativeCamera ? static_cast<uint32_t>(indices.size()) : 9u;
    for (uint32_t i = 0; i < indexCount; ++i) {
        indices[i] = module.Id();
        Emit(module.Types, Constant, {uintType, indices[i], i});
    }
    auto memberId = positionMember < indexCount ? indices[positionMember] : module.Id();
    if (positionMember >= indexCount) Emit(module.Types, Constant, {uintType, memberId, positionMember});
    auto planeArray = module.Id();
    Emit(module.Types, TypeArray, {planeArray, vector, indices[8]});
    auto uniformStruct = module.Id();
    Emit(module.Types, TypeStruct, {uniformStruct, planeArray});
    auto uniformPointer = module.GetType(TypePointer, {Uniform, uniformStruct});
    auto uniformVector = module.GetType(TypePointer, {Uniform, vector});
    auto outputVector = module.GetType(TypePointer, {Output, vector});
    auto uniform = module.Id();
    auto distances = module.Id();
    Emit(module.Types, Variable, {uniformPointer, uniform, Uniform});
    Emit(module.Types, Variable, {outputVector, distances, Output});
    Emit(module.Annotations, Decorate, {planeArray, ArrayStride, 16});
    Emit(module.Annotations, Decorate, {uniformStruct, Block});
    Emit(module.Annotations, MemberDecorate, {uniformStruct, 0, Offset, 0});
    Emit(module.Annotations, Decorate, {uniform, DescriptorSet, set});
    Emit(module.Annotations, Decorate, {uniform, Binding, 0});
    Emit(module.Annotations, Decorate, {distances, Location, location});
    uint32_t camera{}, matrix{}, zero{};
    if (nativeCamera) {
        if (!worldOperand) matrix = module.GetType(TypeMatrix, {vector, 4});
        zero = module.Id();
        Emit(module.Types, Constant, {scalar, zero, 0});
        auto cameraArray = module.Id();
        Emit(module.Types, TypeArray, {cameraArray, vector, indices[14]});
        auto cameraStruct = module.Id();
        Emit(module.Types, TypeStruct, {cameraStruct, cameraArray});
        auto cameraPointer = module.GetType(TypePointer, {Uniform, cameraStruct});
        camera = module.Id();
        Emit(module.Types, Variable, {cameraPointer, camera, Uniform});
        // Layout of rf::sb::PerCamera; the native Vulkan shader already uses
        // this uniform binding. Reuse its bound resource without rebinding it.
        Emit(module.Annotations, Decorate, {cameraArray, ArrayStride, 16});
        Emit(module.Annotations, Decorate, {cameraStruct, Block});
        Emit(module.Annotations, MemberDecorate, {cameraStruct, 0, Offset, 0});
        Emit(module.Annotations, Decorate, {camera, DescriptorSet, 0});
        Emit(module.Annotations, Decorate, {camera, Binding, 2});
    }

    Words result(code.begin(), code.begin() + 5);
    bool main = false;
    bool inserted = false;
    for (size_t offset = 5; offset < code.size();) {
        auto size = code[offset] >> 16;
        auto op = code[offset] & 0xffff;
        auto ins = code.subspan(offset, size);
        if (importGlsl && offset == memoryModel)
            Emit(result, ExtInstImport, {glsl, 0x4c534c47, 0x6474732e, 0x3035342e, 0});
        if (offset == firstType) Append(result, module.Annotations);
        if (offset == firstFunction) Append(result, module.Types);
        if (op == Function) main = size >= 3 && ins[2] == entryFunction;
        if (op == FunctionEnd) main = false;
        if (main && op == Return) {
            auto position = positionVariable;
            if (positionPointer) {
                position = module.Id();
                Emit(result, AccessChain, {outputVector, position, positionVariable, memberId});
            }
            auto coordinate = worldOperand;
            if (!coordinate) {
                coordinate = module.Id();
                Emit(result, Load, {vector, coordinate, position});
            }
            if (!worldOperand && !passPosition && yNegated) {
                auto y = module.Id();
                auto cameraY = module.Id();
                auto cameraCoordinate = module.Id();
                Emit(result, ComponentExtract, {scalar, y, coordinate, 1});
                Emit(result, FNegate, {scalar, cameraY, y});
                Emit(result, CompositeInsert, {vector, cameraCoordinate, cameraY, coordinate, 1});
                coordinate = cameraCoordinate;
            }
            if (nativeCamera) {
                auto cameraWord = [&](uint32_t index) {
                    auto pointer = module.Id();
                    auto value = module.Id();
                    Emit(result, AccessChain, {uniformVector, pointer, camera, indices[0], indices[index]});
                    Emit(result, Load, {vector, value, pointer});
                    return value;
                };
                auto originRelative = worldOperand;
                if (!originRelative) {
                    std::array<uint32_t, 4> columns{};
                    for (uint32_t column = 0; column < columns.size(); ++column) columns[column] = cameraWord(8 + column);
                    auto projection = module.Id();
                    auto inverse = module.Id();
                    originRelative = module.Id();
                    Emit(result, CompositeConstruct, {matrix, projection, columns[0], columns[1], columns[2], columns[3]});
                    Emit(result, ExtInst, {matrix, inverse, glsl, 34, projection});
                    Emit(result, MatrixTimesVector, {vector, originRelative, inverse, coordinate});
                }
                auto translation = cameraWord(13);
                auto component = [&](uint32_t value, uint32_t index) {
                    auto id = module.Id();
                    Emit(result, ComponentExtract, {scalar, id, value, index});
                    return id;
                };
                auto x = component(translation, 0);
                auto y = component(translation, 1);
                auto z = component(translation, 2);
                auto w = component(originRelative, 3);
                auto translationVector = module.Id();
                auto shift = module.Id();
                coordinate = module.Id();
                Emit(result, CompositeConstruct, {vector, translationVector, x, y, z, zero});
                Emit(result, VectorTimesScalar, {vector, shift, translationVector, w});
                Emit(result, FAdd, {vector, coordinate, originRelative, shift});
            }
            auto localPoint = coordinate;
            if (!passPosition) {
                std::array<uint32_t, 4> projected{};
                for (size_t i = 0; i < projected.size(); ++i) {
                    auto rowPointer = module.Id();
                    auto row = module.Id();
                    projected[i] = module.Id();
                    Emit(result, AccessChain, {uniformVector, rowPointer, uniform, indices[0], indices[i]});
                    Emit(result, Load, {vector, row, rowPointer});
                    Emit(result, Dot, {scalar, projected[i], row, coordinate});
                }
                localPoint = module.Id();
                Emit(result, CompositeConstruct, {vector, localPoint, projected[0], projected[1], projected[2], projected[3]});
            }
            Emit(result, Store, {distances, localPoint});
            inserted = true;
        }
        if (offset == entryOffset) {
            auto usesUniformInterface = code[1] >= 0x00010400;
            auto added = 1u + (usesUniformInterface ? 1u + static_cast<uint32_t>(nativeCamera) : 0u);
            result.push_back(((size + added) << 16) | EntryPoint);
            Append(result, ins.subspan(1));
            result.push_back(distances);
            if (usesUniformInterface) result.push_back(uniform);
            if (usesUniformInterface && nativeCamera) result.push_back(camera);
        } else {
            Append(result, ins);
        }
        offset += size;
    }
    if (!inserted) return {};
    result[3] = module.NextId;
    return result;
}

inline std::vector<uint32_t> ProjectVertex(std::span<uint32_t const> code, uint32_t set, uint32_t location,
    bool nativeCamera = false, bool* directWorld = nullptr)
{
    return PatchVertex(code, set, location, nativeCamera, nullptr, false, directWorld);
}

inline std::vector<uint32_t> PassPosition(std::span<uint32_t const> code, uint32_t set, uint32_t location,
    bool& rasterYNegated)
{
    return PatchVertex(code, set, location, false, &rasterYNegated, true);
}

inline std::optional<uint32_t> ProjectVarying(std::span<uint32_t const> vertex,
    std::span<uint32_t const> fragment, uint32_t limit)
{
    using namespace detail;
    if (limit == 0 || limit > 1024) return {};
    std::vector<bool> used(limit);
    for (auto [module, storage] : {std::pair{vertex, Output}, std::pair{fragment, Input}}) {
        if (module.empty()) continue;
        if (module.size() < 5 || module[0] != 0x07230203 || module[3] == 0 || module[3] > 0x100000) return {};
        std::vector<View> declarations(module[3]);
        std::vector<View> decorations;
        std::vector<uint32_t> interfaceTypes;
        for (size_t offset = 5; offset < module.size();) {
            auto size = module[offset] >> 16;
            if (!size || size > module.size() - offset) return {};
            auto instruction = module.subspan(offset, size);
            auto op = instruction[0] & 0xffff;
            if (op >= 19 && op <= 38 && size >= 2 && instruction[1] < declarations.size())
                declarations[instruction[1]] = instruction;
            if (op == Constant && size >= 4 && instruction[2] < declarations.size())
                declarations[instruction[2]] = instruction;
            if (op == Variable && size >= 4 && instruction[2] < declarations.size()) {
                declarations[instruction[2]] = instruction;
                if (instruction[3] == storage && instruction[1] < declarations.size()) {
                    auto pointer = declarations[instruction[1]];
                    if (pointer.size() == 4 && (pointer[0] & 0xffff) == TypePointer) interfaceTypes.push_back(pointer[3]);
                }
            }
            if ((op == Decorate && size == 4 && instruction[2] == Location)
                || (op == MemberDecorate && size == 5 && instruction[3] == Location))
                decorations.push_back(instruction);
            offset += size;
        }
        auto find = [&](uint32_t id) { return id < declarations.size() ? declarations[id] : View{}; };
        auto footprint = [&](auto const& self, View type, uint32_t depth) -> uint32_t {
            if (type.empty() || depth > 12) return 0;
            auto op = type[0] & 0xffff;
            if ((op == TypeInt || op == TypeFloat) && type.size() >= 3) return type[2] <= 64 ? 1 : 0;
            if (op == TypeVector && type.size() == 4) {
                auto scalar = find(type[2]);
                if (scalar.size() < 3 || scalar[2] > 64 || type[3] > 4u) return 0;
                return (scalar[2] * type[3] + 127) / 128;
            }
            if ((op == TypeArray || op == TypeMatrix) && type.size() == 4) {
                auto count = type[3];
                if (op == TypeArray) {
                    auto literal = find(count);
                    if (literal.size() != 4 || (literal[0] & 0xffff) != Constant) return 0;
                    count = literal[3];
                }
                auto element = self(self, find(type[2]), depth + 1);
                return count <= limit && element <= limit ? element * count : 0;
            }
            if (op == TypeStruct) {
                uint32_t total = 0;
                for (auto member : type.subspan(2)) {
                    auto locations = self(self, find(member), depth + 1);
                    if (!locations || locations > limit || total > limit - locations) return 0;
                    total += locations;
                }
                return total;
            }
            return 0;
        };
        for (auto location : decorations) {
            auto target = find(location[1]);
            if (target.empty()) return {};
            View type;
            if (location.size() == 5) {
                if (std::find(interfaceTypes.begin(), interfaceTypes.end(), location[1]) == interfaceTypes.end()) continue;
                if ((target[0] & 0xffff) != TypeStruct || location[2] >= target.size() - 2) return {};
                type = find(target[2 + location[2]]);
            } else {
                if (target.size() < 4 || (target[0] & 0xffff) != Variable) return {};
                if (target[3] != storage) continue;
                auto pointer = find(target[1]);
                if (pointer.size() != 4 || (pointer[0] & 0xffff) != TypePointer) return {};
                type = find(pointer[3]);
            }
            auto start = location.back();
            auto slots = footprint(footprint, type, 0);
            if (!slots || start >= limit || slots > limit - start) return {};
            for (uint32_t i = 0; i < slots; ++i) used[start + i] = true;
        }
    }
    for (uint32_t i = 0; i < limit; ++i) if (!used[i]) return i;
    return {};
}
}
