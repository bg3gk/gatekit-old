#pragma once

#include "DX11BytecodeChecksum.h"
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bg3se::dx11_pixel_mask
{
using Words = std::vector<uint32_t>;
using View = std::span<uint32_t const>;
inline constexpr uint32_t DxBc = 0x43425844, Shader = 0x52444853, ExtendedShader = 0x58454853;
inline constexpr uint32_t Input = 0x4e475349, Input1 = 0x31475349, Output = 0x4e47534f, Output1 = 0x3147534f;
inline constexpr uint32_t VaryingDeclaration = 98, PositionDeclaration = 100, Temps = 104, GlobalFlags = 106, Return = 62;
inline constexpr char PositionSemantic[] = "SV_Position", SurfaceSemantic[] = "GATEKITSURFACE";
inline constexpr uint32_t Resource = 88, ConstantBuffer = 89;
inline constexpr uint32_t Discard = 13, ConditionalReturn = 63, CustomData = 53;
inline constexpr uint32_t Call = 4, ConditionalCall = 5, Label = 44;
inline constexpr uint32_t RawResource = 161, StructuredResource = 162;
inline constexpr uint32_t ForceEarlyDepthStencil = 1u << 13;

inline uint32_t Opcode(View instruction)
{
    return instruction[0] & 0x7ff;
}

struct Part
{
    uint32_t Type;
    View Data;
};

inline std::optional<std::vector<Part>> Parts(View blob)
{
    if (blob.size()<8 || blob[0]!=DxBc || blob[6]!=blob.size_bytes() || blob[7]>blob.size()-8) return {};
    std::vector<Part> parts;
    for (auto offset:blob.subspan(8,blob[7])) {
        if (offset%4 || offset/4+2>blob.size()) return {};
        auto part=blob.subspan(offset/4);
        if (part[1]%4 || part[1]/4>part.size()-2) return {};
        parts.push_back({part[0],part.subspan(2,part[1]/4)});
    }
    return parts;
}

inline View Bytecode(std::vector<Part> const& parts)
{
    for (auto const& part:parts)
        if (part.Type==Shader || part.Type==ExtendedShader) return part.Data;
    return {};
}

inline std::optional<std::vector<View>> Instructions(View p)
{
    if (p.size()<2 || p[0]!=0x50 || p[1]!=p.size()) return {};
    std::vector<View> instructions;
    for (size_t i=2;i<p.size();) {
        auto opcode=p[i]&0x7ff;
        auto length=(p[i]>>24)&0x7f;
        if (opcode==CustomData && i+1<p.size()) length=p[i+1];
        if (!length || length>p.size()-i) return {};
        instructions.push_back(p.subspan(i,length));
        i+=length;
    }
    return instructions;
}

inline Words Serialize(std::vector<Part> const& parts)
{
    Words output(8+parts.size());
    output[0]=DxBc;
    output[5]=1;
    output[7]=static_cast<uint32_t>(parts.size());
    for (size_t i=0;i<parts.size();++i) {
        auto const& p=parts[i];
        output[8+i]=static_cast<uint32_t>(output.size()*4);
        output.push_back(p.Type);
        output.push_back(static_cast<uint32_t>(p.Data.size_bytes()));
        output.insert(output.end(),p.Data.begin(),p.Data.end());
    }
    output[6]=static_cast<uint32_t>(output.size()*4);
    auto digest=Checksum(std::as_bytes(std::span(output)).subspan(20));
    std::copy(digest.begin(),digest.end(),output.begin()+1);
    return output;
}

struct Signature
{
    uint32_t PartType;
    View Data;
    uint32_t RowSize;
    uint32_t StreamOffset;
    uint32_t PositionReg;
    std::optional<uint32_t> PositionRow;

    uint32_t PositionReadMask() const
    {
        if (!PositionRow) return 0;
        auto row = Data.subspan(2 + *PositionRow * RowSize + StreamOffset);
        return (row[5] >> 8) & 0xf;
    }
};

inline std::optional<Signature> ReadSignature(std::vector<Part> const& parts, bool surface = false)
{
    for (auto const& part:parts) {
        if (part.Type!=Input && part.Type!=Input1) continue;
        auto stride=part.Type==Input ? 6u : 8u;
        auto stream=part.Type==Input ? 0u : 1u;
        if (part.Data.size()<2 || part.Data[1]!=8 || part.Data[0]>(part.Data.size()-2)/stride) return {};
        std::optional<uint32_t> posRow;
        uint32_t posReg=0, nextReg=0;
        for (uint32_t i=0;i<part.Data[0];++i) {
            auto row=part.Data.subspan(2+i*stride+stream,stride-stream);
            if (row[4]==UINT32_MAX) continue; // registerless raster inputs
            if (row[4]>=32) return {};
            nextReg=(std::max)(nextReg,row[4]+1);
            bool matches = row[2] == 1;
            if (surface) {
                auto nameOffset = row[0];
                if (nameOffset >= part.Data.size_bytes()) return {};
                auto name = reinterpret_cast<char const*>(part.Data.data()) + nameOffset;
                auto end = static_cast<char const*>(std::memchr(name, 0, part.Data.size_bytes() - nameOffset));
                if (!end) return {};
                matches = row[1] == 0 && row[2] == 0 && std::string_view(name, end) == SurfaceSemantic;
            }
            if (matches) { posRow=i; posReg=row[4]; }
        }
        if (!posRow && nextReg>=32) return {};
        return Signature{part.Type,part.Data,stride,stream,posRow ? posReg : nextReg,posRow};
    }
    return {};
}

inline std::optional<uint32_t> PositionRegister(View native, std::string* reason = nullptr)
{
    auto parts=Parts(native);
    if (!parts) {
        if (reason) *reason = "native DXBC container has an invalid part table";
        return {};
    }
    auto signature=ReadSignature(*parts);
    if (reason) *reason = signature ? "" : "native input signature is unsupported or has no free register";
    return signature ? std::optional(signature->PositionReg) : std::nullopt;
}

inline std::optional<uint32_t> SurfaceRegister(View native)
{
    auto parts = Parts(native);
    auto signature = parts ? ReadSignature(*parts, true) : std::nullopt;
    if (!signature || signature->PositionRow) return {};
    return signature->PositionReg;
}

inline Words UpdatePositionSignature(Signature const& input, uint32_t mask, bool surface = false)
{
    auto positionReadMask=(mask>>4)<<8;
    if (input.PositionRow) {
        Words patched(input.Data.begin(),input.Data.end());
        auto row=patched.data()+2+*input.PositionRow*input.RowSize+input.StreamOffset;
        row[5]|=positionReadMask;
        return patched;
    }
    auto oldTableEnd=2+input.Data[0]*input.RowSize;
    Words patched(input.Data.begin(),input.Data.begin()+oldTableEnd);
    ++patched[0];
    for (uint32_t i=0;i<input.Data[0];++i) patched[2+i*input.RowSize+input.StreamOffset]+=4*input.RowSize;
    auto nameOffset=static_cast<uint32_t>((input.Data.size()+input.RowSize)*4);
    if (input.StreamOffset) patched.push_back(0);
    constexpr uint32_t float32=3;
    patched.insert(patched.end(),{nameOffset,0,surface ? 0u : 1u,float32,input.PositionReg,0xf|positionReadMask});
    if (input.StreamOffset) patched.push_back(0);
    patched.insert(patched.end(),input.Data.begin()+oldTableEnd,input.Data.end());
    auto name = surface ? SurfaceSemantic : PositionSemantic;
    auto nameLength = surface ? sizeof(SurfaceSemantic) : sizeof(PositionSemantic);
    auto nameWord = patched.size();
    patched.resize(nameWord + (nameLength + 3) / 4);
    std::memcpy(patched.data() + nameWord, name, nameLength);
    return patched;
}

enum class MaskPlacement { Prefix, BeforeReturn };

// The SM5.0 void mask may read SV_Position and disjoint typed SRVs and constant
// buffers, and may write temporaries. At a terminal return all native temporary
// values are dead, so the mask can reuse them after native derivatives execute.
inline std::optional<Words> GraftMask(View native, View prefix, std::string* reason,
    MaskPlacement placement, bool surface)
{
    if (reason) reason->clear();
    auto reject = [&](std::string message) -> std::optional<Words> {
        if (reason) *reason = std::move(message);
        return {};
    };
    auto nativeParts=Parts(native), prefixParts=Parts(prefix);
    if (!nativeParts) return reject("native DXBC container has an invalid part table");
    if (!prefixParts) return reject("mask DXBC container has an invalid part table");
    auto nativeSignature=ReadSignature(*nativeParts, surface), prefixSignature=ReadSignature(*prefixParts, surface);
    auto semantic = surface ? SurfaceSemantic : PositionSemantic;
    if (!nativeSignature) return reject("native input signature is unsupported or has no free register");
    if (surface && nativeSignature->PositionRow) return reject("native input already uses GATEKITSURFACE0");
    if (!prefixSignature || !prefixSignature->PositionRow)
        return reject("mask input signature has no " + std::string(semantic));
    if (surface && prefixSignature->PositionReg >= nativeSignature->PositionReg)
        nativeSignature->PositionReg = prefixSignature->PositionReg;
    if (nativeSignature->PositionReg != prefixSignature->PositionReg)
        return reject(std::string(semantic) + " register mismatch: native v" + std::to_string(nativeSignature->PositionReg)
            + ", mask v" + std::to_string(prefixSignature->PositionReg));
    auto positionReg=nativeSignature->PositionReg;
    auto nativeCode = Bytecode(*nativeParts);
    auto maskCode = Bytecode(*prefixParts);
    if (nativeCode.empty()) return reject("native DXBC has no SHDR/SHEX program");
    if (maskCode.empty()) return reject("mask DXBC has no SHDR/SHEX program");
    if (nativeCode[0] != 0x50) return reject("native shader token version is not ps_5_0: " + std::to_string(nativeCode[0]));
    if (maskCode[0] != 0x50) return reject("mask shader token version is not ps_5_0: " + std::to_string(maskCode[0]));
    auto material=Instructions(nativeCode), mask=Instructions(maskCode);
    if (!material) return reject("native instruction stream has invalid token lengths");
    if (!mask || mask->empty() || Opcode(mask->back()) != Return) return reject("mask instruction stream has no terminal return");
    bool earlyDepth = false;
    bool nativeDiscard = false;
    bool terminalReturn = false;
    for (auto instruction : *material) {
        auto op = Opcode(instruction);
        // Dynamic linkage and UAV writes need separate material semantics.
        if ((op >= 144 && op <= 146) || (op >= 156 && op <= 158))
            return reject("native shader uses dynamic linkage or UAV declaration opcode " + std::to_string(op));
        if (placement == MaskPlacement::BeforeReturn
            && (op == Call || op == ConditionalCall || op == Label || op == ConditionalReturn))
            return reject("native shader uses a subroutine or conditional return opcode " + std::to_string(op));
        earlyDepth |= op == GlobalFlags && (instruction[0] & ForceEarlyDepthStencil) != 0;
        nativeDiscard |= op == Discard;
        terminalReturn |= op == Return;
    }
    // Clearing forced early depth must not change the original discard's depth
    // behavior in the unmasked part of the draw.
    if (earlyDepth && nativeDiscard) return reject("native shader combines forced early depth with discard");
    if (placement == MaskPlacement::BeforeReturn && !terminalReturn)
        return reject("native shader has no terminal return");

    Words filtered, bindings;
    auto sameBinding=[](View a, View b) {
        if (a.size()<3 || b.size()<3 || a[2]!=b[2]) return false;
        auto x=Opcode(a), y=Opcode(b);
        return x==y || (x==Resource && (y==RawResource || y==StructuredResource));
    };
    uint32_t positionMask=0, tempCount=0;
    bool discards = false;
    View positionDeclaration;
    auto matchesInput = [surface, positionReg](View instruction) {
        if (surface) {
            constexpr uint32_t linearPerspective = 2;
            return Opcode(instruction) == VaryingDeclaration && instruction.size() == 3
                && instruction[2] == positionReg && ((instruction[0] >> 11) & 0xf) == linearPerspective;
        }
        return Opcode(instruction) == PositionDeclaration && instruction.size() == 4
            && instruction[2] == positionReg && instruction[3] == 1;
    };
    for (auto instr : std::span(*mask).first(mask->size() - 1)) {
        auto op=Opcode(instr);
        if (op==GlobalFlags) continue;
        if (op==Return || op==ConditionalReturn) return reject("mask contains an early return");
        discards |= op == Discard;
        if (op==Temps && instr.size()==2) { tempCount=instr[1]; continue; }
        if (matchesInput(instr)) {
            positionMask=instr[1]&0xf0;
            positionDeclaration=instr;
            continue;
        }
        if ((op==Resource || op==ConstantBuffer) && instr.size()==4) {
            if (std::any_of(material->begin(),material->end(),[&](View original){return sameBinding(instr,original);}))
                return reject("mask binding collides with native "
                    + std::string(op == Resource ? "t" : "b") + std::to_string(instr[2]));
            bindings.insert(bindings.end(),instr.begin(),instr.end());
            continue;
        }
        if ((op>=88 && op<=106) || op==CustomData || op==RawResource || op==StructuredResource)
            return reject("unsupported mask declaration opcode " + std::to_string(op));
        filtered.insert(filtered.end(),instr.begin(),instr.end());
    }
    if (!positionMask) return reject("mask has no supported " + std::string(semantic) + " instruction declaration");
    if (!discards) return reject("mask has no discard instruction");

    Words patched{0x50,0};
    bool foundPosition=false, foundTemps=false, inserted=false, insertedBindings=false;
    for (auto instr:*material) {
        auto op=Opcode(instr);
        if (!insertedBindings && op!=GlobalFlags) {
            patched.insert(patched.end(),bindings.begin(),bindings.end());
            insertedBindings=true;
        }
        if (!inserted && !(op>=88 && op<=106) && op!=CustomData && op!=RawResource && op!=StructuredResource) {
            if (!foundPosition) {
                if (nativeSignature->PositionReadMask() != 0)
                    return reject("native signature includes SV_Position v" + std::to_string(positionReg)
                        + " with a nonzero read mask but the shader has no matching declaration");
                patched.insert(patched.end(),positionDeclaration.begin(),positionDeclaration.end());
            }
            if (!foundTemps && tempCount) patched.insert(patched.end(),{(2u<<24)|Temps,tempCount});
            if (placement == MaskPlacement::Prefix) patched.insert(patched.end(),filtered.begin(),filtered.end());
            inserted=true;
        }
        if (placement == MaskPlacement::BeforeReturn && op == Return)
            patched.insert(patched.end(),filtered.begin(),filtered.end());
        auto at=patched.size();
        patched.insert(patched.end(),instr.begin(),instr.end());
        if (op==GlobalFlags) patched[at]&=~ForceEarlyDepthStencil;
        if (matchesInput(instr)) {
            patched[at+1]|=positionMask;
            foundPosition=true;
        }
        if (op==Temps && instr.size()==2) {
            patched[at+1]=(std::max)(patched[at+1],tempCount);
            foundTemps=true;
        }
    }
    if (!inserted) return reject("native shader has no executable instruction block");
    patched[1]=static_cast<uint32_t>(patched.size());
    auto signature=UpdatePositionSignature(*nativeSignature,positionMask,surface);
    std::vector<Part> selected;
    for (auto const& part:*nativeParts) {
        if (part.Type==Shader || part.Type==ExtendedShader) selected.push_back({part.Type,patched});
        else if (part.Type==Output || part.Type==Output1) selected.push_back(part);
        else if (part.Type==nativeSignature->PartType) selected.push_back({part.Type,signature});
    }
    return Serialize(selected);
}

inline std::optional<Words> GraftPositionMask(View native, View prefix, std::string* reason = nullptr,
    MaskPlacement placement = MaskPlacement::Prefix)
{
    return GraftMask(native, prefix, reason, placement, false);
}

inline std::optional<Words> GraftSurfaceMask(View native, View prefix, std::string* reason = nullptr,
    MaskPlacement placement = MaskPlacement::BeforeReturn)
{
    return GraftMask(native, prefix, reason, placement, true);
}
}
