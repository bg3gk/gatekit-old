#pragma once

BEGIN_SE()

struct SkeletonBone
{
    FixedString Name;
    int16_t Index;
};

struct SkeletonSocket
{
    Transform Transform;
    FixedString Name;
    int16_t BoneConstraintIndex;
    int16_t BoneIndex;
    int16_t ConstraintsPos;
    int16_t ConstraintsRot;
    int16_t UpdatedSocketConstraint;
    glm::vec3 ConstraintTranslationOffset;
    glm::mat3 ConstraintRotationOffset;
};

struct SkeletonContent;

struct Skeleton : public ProtectedGameObject<Skeleton>
{
    [[bg3::hidden]] void* VMT;
    FixedString RagdollResourceID;
    FixedString ID;
    FixedString SpringResourceID;
    FixedString DynamicPhysicsResourceID;
    FixedString SoftbodyResourceID;
    FixedString ClothColliderResourceID;
    FixedString MirrorTableResourceID;
    FixedString IKRigResourceID;
    FixedString field_28;
    phx::PhysicsSkinnedObject* Physics;
    bool IsVisible;
    [[bg3::hidden]] SkeletonBone* Bones;
    HashMap<FixedString, Array<FixedString>> BoneGroups;
    Array<SkeletonSocket> Sockets;
    uint16_t BoneCount;
    std::array<uint16_t, 6> SoundBoneIndices;
    std::array<float, 10> SoundActivationRanges;
    SkeletonContent* SkeletonContent;

    //# P_FUN(GetBoneModelTransform, Skeleton::GetBoneModelTransform)
    std::optional<glm::mat4> GetBoneModelTransform(int32_t index) const;

    // The attachment uses the position in Bones. The short stored beside the
    // name describes the hierarchy and is not the attachment index.
    //# P_FUN(FindBoneIndex, Skeleton::FindBoneIndex)
    std::optional<int32_t> FindBoneIndex(FixedString const& name) const
    {
        if (Bones != nullptr && name) {
            for (uint16_t i = 0; i < BoneCount; ++i) {
                if (Bones[i].Name == name) return i;
            }
        }

        return {};
    }
};

struct SkeletonContent : public ProtectedGameObject<SkeletonContent>
{
    [[bg3::hidden]] void* VMT;
    FixedString Name;
};

END_SE()
