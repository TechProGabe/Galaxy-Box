// Compile-time checks that Petari's types still lie over the pack's bytes the way the Wii's compiler laid them out, and
// that names and whole words agree for bit fields. Nothing here makes code or data.
//
// It reads Petari's headers, so it needs the game's flags, not the port's:
//   clang++ $(tools/parse_petari.py --print-flags) -DGXB_GAME_BUILD -O2 -c -o x.o src/port/layout_asserts.cpp
// Without GXB_GAME_BUILD it is empty, so the port's own build can pick it up like any other file in src/.
//
// Sizes and offsets are the ones in Petari's comments. The nw4r types have none there; for those they follow from the
// readers' strides and the file format. A type with a `bool` in it is safe only if the pack stores 0 or 1.
//
// Not here: archives are read as the list in docs/prep-tool.md (below), not as RARC. Meshes have their own checks in
// include/gxb/mesh.h. Movies (THP) stay big-endian and belong to src/sdk/thp/. JPAResourceHeader and CMapInfoScan are
// declared inside their .cpp files and checked there.
#ifdef GXB_GAME_BUILD
#include "Game/Util/JMapInfo.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/NPC/TalkNodeCtrl.hpp"
#include "Game/Camera/CameraAnim.hpp"
#include "Game/Map/KCollision.hpp"
#include "JSystem/J3DGraphLoader/J3DModelLoader.hpp"
#include "JSystem/J3DGraphLoader/J3DJointFactory.hpp"
#include "JSystem/J3DGraphLoader/J3DShapeFactory.hpp"
#include "JSystem/J3DGraphLoader/J3DMaterialFactory.hpp"
#include "JSystem/J3DGraphLoader/J3DMaterialFactory_v21.hpp"
#include "JSystem/J3DGraphAnimator/J3DJointTree.hpp"
#include "JSystem/J3DGraphBase/J3DShape.hpp"
#include "JSystem/J3DGraphBase/J3DMatBlock.hpp"
#include "JSystem/JUtility/JUTPalette.hpp"
#include "JSystem/JUtility/JUTNameTab.hpp"
#include "JSystem/JUtility/JUTTexture.hpp"
#include "JSystem/J3DGraphAnimator/J3DAnimation.hpp"
#include "JSystem/JParticle/JPABaseShape.hpp"
#include "JSystem/JParticle/JPAChildShape.hpp"
#include "JSystem/JParticle/JPADynamicsBlock.hpp"
#include "JSystem/JParticle/JPAExTexShape.hpp"
#include "JSystem/JParticle/JPAExtraShape.hpp"
#include "JSystem/JParticle/JPAFieldBlock.hpp"
#include "JSystem/JParticle/JPATexture.hpp"
#include "nw4r/lyt/resources.h"
#include "nw4r/ut/binaryFileFormat.h"
#include "nw4r/ut/ResFont.h"
#include "revolution/tpl.h"
#include "JSystem/JAudio2/JASBNKParser.hpp"
#include "JSystem/JAudio2/JASWSParser.hpp"
#include "JSystem/JAudio2/JASAramStream.hpp"
#include "JSystem/JAudio2/JAUSeqCollection.hpp"
#include "JSystem/JAudio2/JAUSoundAnimator.hpp"
#include "JSystem/JAudio2/JAUSoundTable.hpp"
#include "JSystem/JAudio2/JAUStreamFileTable.hpp"
#include "Game/AudioLib/AudRemixMgr.hpp"
#include "Game/RhythmLib/AudChordInfo.hpp"
#include "Game/RhythmLib/AudMePlayer.hpp"
#include "Game/Speaker/SpkTable.hpp"
#include "Game/Speaker/SpkWave.hpp"
#include "Game/System/SaveDataFileAccessor.hpp"
#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/LiveActor/Binder.hpp"
#include "Game/Player/RushEndInfo.hpp"
#include "Game/RhythmLib/AudMeSeqReader.hpp"
#include "Game/Util/Color.hpp"
#include "JSystem/JAudio2/JASChannel.hpp"
#include "JSystem/JAudio2/JASSeqReader.hpp"
#include "JSystem/JAudio2/JAUAudible.hpp"
#include "JSystem/JUtility/TColor.hpp"
#include "nw4r/ut/Color.h"

#define JOIN2(a, b) a##b
#define JOIN(a, b) JOIN2(a, b)
#define SIZE(type, bytes) static_assert(sizeof(type) == bytes, #type " changed size")
#define F(field, offset) static_assert(__builtin_offsetof(T, field) == offset, #field " moved");
#define LAYOUT(type, bytes, fields)                                                                                    \
    struct JOIN(Check, __LINE__) {                                                                                     \
        using T = type;                                                                                                \
        SIZE(type, bytes);                                                                                             \
        fields                                                                                                         \
    }

namespace {

// Tables, messages, cameras, collision

LAYOUT(JMapData, 0x10, F(mNumEntries, 0x0) F(mNumFields, 0x4) F(mDataOffset, 0x8) F(mEntrySize, 0xC) F(mItems, 0x10));
LAYOUT(JMapItem, 0xC, F(mHash, 0x0) F(mMask, 0x4) F(mOffsData, 0x8) F(mShift, 0xA) F(mType, 0xB));
LAYOUT(MessageInfoBlock, 0x10, F(mMagic, 0x0) F(mBlockSize, 0x4) F(mItemCount, 0x8) F(mItemSize, 0xA) F(_C, 0xC));
LAYOUT(MessageDataBlock, 0x8, F(mMagic, 0x0) F(mBlockSize, 0x4));
LAYOUT(MessageFlowBlock, 0x10, F(mMagic, 0x0) F(mBlockSize, 0x4) F(mNodeCount, 0x8) F(_A, 0xA) F(_C, 0xC));
LAYOUT(MessageFLI1Block, 0x8, F(mMagic, 0x0) F(mBlockSize, 0x4));
LAYOUT(TalkNode, 0x8, F(mNodeType, 0x0) F(mGroupID, 0x1) F(mIndex, 0x2) F(mUnknown, 0x4) F(mNextIdx, 0x4)
       F(mNextGroup, 0x6));
LAYOUT(MessageSystem::FlowNodeEvent, 0x8, F(mFlowType, 0x0) F(mEventType, 0x1) F(mBranchID, 0x2) F(mArg, 0x4));
LAYOUT(CanmFileHeader, 0x20, F(mMagic, 0x0) F(mType, 0x4) F(_8, 0x8) F(_C, 0xC) F(_10, 0x10) F(_14, 0x14)
       F(mNrFrames, 0x18) F(mValueOffset, 0x1C));
LAYOUT(CanmKeyFrameComponentInfo, 0xC, F(mCount, 0x0) F(mOffset, 0x4) F(mType, 0x8));
LAYOUT(CanmKeyFrameInfo, 0x60, F(mPosX, 0x0) F(mPosY, 0xC) F(mPosZ, 0x18) F(mWatchPosX, 0x24) F(mWatchPosY, 0x30)
       F(mWatchPosZ, 0x3C) F(mTwist, 0x48) F(mFovy, 0x54));
LAYOUT(CamnFrameComponentInfo, 0x8, F(mCount, 0x0) F(mOffset, 0x4));
LAYOUT(CanmFrameInfo, 0x40, F(mPosX, 0x0) F(mPosY, 0x8) F(mPosZ, 0x10) F(mWatchPosX, 0x18) F(mWatchPosY, 0x20)
       F(mWatchPosZ, 0x28) F(mTwist, 0x30) F(mFovy, 0x38));
LAYOUT(KCLFile, 0x38, F(mPosOffset, 0x0) F(mNormOffset, 0x4) F(mPrismOffset, 0x8) F(mOctreeOffset, 0xC)
       F(mThickness, 0x10) F(mMin, 0x14) F(mXMask, 0x20) F(mYMask, 0x24) F(mZMask, 0x28) F(mBlockWidthShift, 0x2C)
       F(mBlockXShift, 0x30) F(mBlockXYShift, 0x34));
LAYOUT(KC_PrismData, 0x10, F(mHeight, 0x0) F(mPositionIndex, 0x4) F(mNormalIndex, 0x6) F(mEdgeIndices, 0x8)
       F(mAttribute, 0xE));

// Models: what is left of J3D once meshes are converted

LAYOUT(J3DModelFileData, 0x28, F(mMagic1, 0x0) F(mMagic2, 0x4) F(_8, 0x8) F(mBlockNum, 0xC) F(_10, 0x10)
       F(mBlocks, 0x20));
LAYOUT(J3DModelBlock, 0x8, F(mBlockType, 0x0) F(mBlockSize, 0x4));
LAYOUT(J3DModelInfoBlock, 0x18, F(mFlags, 0x8) F(mPacketNum, 0xC) F(mVtxNum, 0x10) F(mpHierarchy, 0x14));
LAYOUT(J3DVertexBlock, 0x40, F(mpVtxAttrFmtList, 0x8) F(mpVtxPosArray, 0xC) F(mpVtxNrmArray, 0x10)
       F(mpVtxNBTArray, 0x14) F(mpVtxColorArray, 0x18) F(mpVtxTexCoordArray, 0x20));
LAYOUT(J3DEnvelopeBlock, 0x1C, F(mWEvlpMtxNum, 0x8) F(mpWEvlpMixMtxNum, 0xC) F(mpWEvlpMixIndex, 0x10)
       F(mpWEvlpMixWeight, 0x14) F(mpInvJointMtx, 0x18));
LAYOUT(J3DDrawBlock, 0x14, F(mMtxNum, 0x8) F(mpDrawMtxFlag, 0xC) F(mpDrawMtxIndex, 0x10));
LAYOUT(J3DJointBlock, 0x18, F(mJointNum, 0x8) F(mpJointInitData, 0xC) F(mpIndexTable, 0x10) F(mpNameTable, 0x14));
LAYOUT(J3DMaterialBlock, 0x84, F(mMaterialNum, 0x8) F(mpMaterialInitData, 0xC) F(mpMaterialID, 0x10)
       F(mpNameTable, 0x14) F(mpIndInitData, 0x18) F(mpCullMode, 0x1C) F(mpMatColor, 0x20) F(mpColorChanNum, 0x24)
       F(mpColorChanInfo, 0x28) F(mpAmbColor, 0x2C) F(mpLightInfo, 0x30) F(mpTexGenNum, 0x34) F(mpTexCoordInfo, 0x38)
       F(mpTexCoord2Info, 0x3C) F(mpTexMtxInfo, 0x40) F(field_0x44, 0x44) F(mpTexNo, 0x48) F(mpTevOrderInfo, 0x4C)
       F(mpTevColor, 0x50) F(mpTevKColor, 0x54) F(mpTevStageNum, 0x58) F(mpTevStageInfo, 0x5C)
       F(mpTevSwapModeInfo, 0x60) F(mpTevSwapModeTableInfo, 0x64) F(mpFogInfo, 0x68) F(mpAlphaCompInfo, 0x6C)
       F(mpBlendInfo, 0x70) F(mpZModeInfo, 0x74) F(mpZCompLoc, 0x78) F(mpDither, 0x7C) F(mpNBTScaleInfo, 0x80));
LAYOUT(J3DMaterialBlock_v21, 0x78, F(mMaterialNum, 0x8) F(mpMaterialInitData, 0xC) F(mpMaterialID, 0x10)
       F(mpNameTable, 0x14) F(mpCullMode, 0x18) F(mpMatColor, 0x1C) F(mpColorChanNum, 0x20) F(mpColorChanInfo, 0x24)
       F(mpTexGenNum, 0x28) F(mpTexCoordInfo, 0x2C) F(mpTexCoord2Info, 0x30) F(mpTexMtxInfo, 0x34)
       F(field_0x38, 0x38) F(mpTexNo, 0x3C) F(mpTevOrderInfo, 0x40) F(mpTevColor, 0x44) F(mpTevKColor, 0x48)
       F(mpTevStageNum, 0x4C) F(mpTevStageInfo, 0x50) F(mpTevSwapModeInfo, 0x54) F(mpTevSwapModeTableInfo, 0x58)
       F(mpFogInfo, 0x5C) F(mpAlphaCompInfo, 0x60) F(mpBlendInfo, 0x64) F(mpZModeInfo, 0x68) F(mpZCompLoc, 0x6C)
       F(mpDither, 0x70) F(mpNBTScaleInfo, 0x74));
LAYOUT(J3DMaterialDLBlock, 0x24, F(mMaterialNum, 0x8) F(mpDisplayListInit, 0xC) F(mpPatchingInfo, 0x10)
       F(mpCurrentMtxInfo, 0x14) F(mpMaterialMode, 0x18) F(_1C, 0x1C) F(mpNameTable, 0x20));
LAYOUT(J3DShapeBlock, 0x2C, F(mShapeNum, 0x8) F(mpShapeInitData, 0xC) F(mpIndexTable, 0x10) F(mpNameTable, 0x14)
       F(mpVtxDescList, 0x18) F(mpMtxTable, 0x1C) F(mpDisplayListData, 0x20) F(mpMtxInitData, 0x24)
       F(mpDrawInitData, 0x28));
LAYOUT(J3DTextureBlock, 0x14, F(mTextureNum, 0x8) F(mpTextureRes, 0xC) F(mpNameTable, 0x10));
LAYOUT(J3DModelHierarchy, 0x4, F(mType, 0x0) F(mValue, 0x2));
LAYOUT(J3DTransformInfo, 0x20, F(mScale, 0x0) F(mRotation, 0xC) F(_12, 0x12) F(mTranslate, 0x14));
LAYOUT(J3DJointInitData, 0x40, F(mKind, 0x0) F(mScaleCompensate, 0x2) F(mTransformInfo, 0x4) F(mRadius, 0x24)
       F(mMin, 0x28) F(mMax, 0x34));
LAYOUT(J3DShapeInitData, 0x28, F(mShapeMtxType, 0x0) F(mMtxGroupNum, 0x2) F(mVtxDescListIndex, 0x4)
       F(mMtxInitDataIndex, 0x6) F(mDrawInitDataIndex, 0x8) F(mRadius, 0xC) F(mMin, 0x10) F(mMax, 0x1C));
LAYOUT(J3DShapeMtxInitData, 0x8, F(mUseMtxIndex, 0x0) F(mUseMtxCount, 0x2) F(mFirstUseMtxIndex, 0x4));
LAYOUT(J3DShapeDrawInitData, 0x8, F(mDisplayListSize, 0x0) F(mDisplayListIndex, 0x4));
LAYOUT(J3DMaterialInitData, 0x14C, F(mMaterialMode, 0x0) F(mCullModeIdx, 0x1) F(mColorChanNumIdx, 0x2)
       F(mTexGenNumIdx, 0x3) F(mTevStageNumIdx, 0x4) F(mZCompLocIdx, 0x5) F(mZModeIdx, 0x6) F(mDitherIdx, 0x7)
       F(mMatColorIdx, 0x8) F(mColorChanIdx, 0xC) F(mAmbColorIdx, 0x14) F(field_0x018, 0x18) F(mTexCoordIdx, 0x28)
       F(field_0x038, 0x38) F(mTexMtxIdx, 0x48) F(field_0x058, 0x58) F(mTexNoIdx, 0x84) F(mTevKColorIdx, 0x94)
       F(mTevKColorSel, 0x9C) F(mTevKAlphaSel, 0xAC) F(mTevOrderIdx, 0xBC) F(mTevColorIdx, 0xDC)
       F(mTevStageIdx, 0xE4) F(mTevSwapModeIdx, 0x104) F(mTevSwapModeTableIdx, 0x124) F(field_0x12c, 0x12C)
       F(mFogIdx, 0x144) F(mAlphaCompIdx, 0x146) F(mBlendIdx, 0x148) F(mNBTScaleIdx, 0x14A));
LAYOUT(J3DMaterialInitData_v21, 0x138, F(mMaterialMode, 0x0) F(mCullModeIdx, 0x1) F(mColorChanNumIdx, 0x2)
       F(mTexGenNumIdx, 0x3) F(mTevStageNumIdx, 0x4) F(mZCompLocIdx, 0x5) F(mZModeIdx, 0x6) F(mDitherIdx, 0x7)
       F(mMatColorIdx, 0x8) F(mColorChanIdx, 0xC) F(mTexCoordIdx, 0x14) F(field_0x038, 0x24) F(mTexMtxIdx, 0x34)
       F(field_0x058, 0x44) F(mTexNoIdx, 0x70) F(mTevKColorIdx, 0x80) F(mTevKColorSel, 0x88) F(mTevKAlphaSel, 0x98)
       F(mTevOrderIdx, 0xA8) F(mTevColorIdx, 0xC8) F(mTevStageIdx, 0xD0) F(mTevSwapModeIdx, 0xF0)
       F(mTevSwapModeTableIdx, 0x110) F(field_0x12c, 0x118) F(mFogIdx, 0x130) F(mAlphaCompIdx, 0x132)
       F(mBlendIdx, 0x134) F(mNBTScaleIdx, 0x136));
LAYOUT(J3DIndInitData, 0x138, F(mEnabled, 0x0) F(mIndTexStageNum, 0x1) F(field_0x002, 0x2) F(mIndTexOrderInfo, 0x4)
       F(field_0x010, 0x10) F(mIndTexMtxInfo, 0x14) F(mIndTexCoordScaleInfo, 0x68) F(field_0x074, 0x74)
       F(mIndTevStageInfo, 0x78));
LAYOUT(J3DLightInfo, 0x34, F(mLightPosition, 0x0) F(mLightDirection, 0xC) F(mColor, 0x18) F(mCosAtten, 0x1C)
       F(mDistAtten, 0x28));
LAYOUT(J3DColorChanInfo, 0x8, F(mEnable, 0x0) F(mMatSrc, 0x1) F(mLightMask, 0x2) F(mDiffuseFn, 0x3) F(mAttnFn, 0x4)
       F(mAmbSrc, 0x5) F(pad, 0x6));
LAYOUT(J3DTexCoordInfo, 0x4, F(mTexGenType, 0x0) F(mTexGenSrc, 0x1) F(mTexGenMtx, 0x2) F(pad, 0x3));
LAYOUT(J3DTextureSRTInfo, 0x14, F(mScaleX, 0x0) F(mScaleY, 0x4) F(mRotation, 0x8) F(mTranslationX, 0xC)
       F(mTranslationY, 0x10));
LAYOUT(J3DTexMtxInfo, 0x64, F(mProjection, 0x0) F(mInfo, 0x1) F(field_0x2, 0x2) F(field_0x3, 0x3) F(mCenter, 0x4)
       F(mSRT, 0x10) F(mEffectMtx, 0x24));
LAYOUT(J3DTevOrderInfo, 0x4, F(mTexCoord, 0x0) F(mTexMap, 0x1) F(mColorChan, 0x2) F(field_0x3, 0x3));
LAYOUT(J3DTevStageInfo, 0x14, F(field_0x0, 0x0) F(mTevColorOp, 0x1) F(mTevColorAB, 0x2) F(mTevColorCD, 0x3)
       F(field_0x4, 0x4) F(mTevAlphaOp, 0x5) F(mTevAlphaAB, 0x6) F(mTevSwapModeInfo, 0x7) F(field_0x8, 0x8)
       F(field_0x9, 0x9) F(field_0xa, 0xA) F(field_0xb, 0xB) F(field_0xc, 0xC) F(field_0xd, 0xD) F(field_0xe, 0xE)
       F(field_0xf, 0xF) F(field_0x10, 0x10) F(field_0x11, 0x11) F(field_0x12, 0x12) F(field_0x13, 0x13));
LAYOUT(J3DTevSwapModeInfo, 0x4, F(mRasSel, 0x0) F(mTexSel, 0x1) F(field_0x2, 0x2) F(field_0x3, 0x3));
LAYOUT(J3DTevSwapModeTableInfo, 0x4, F(field_0x0, 0x0) F(field_0x1, 0x1) F(field_0x2, 0x2) F(field_0x3, 0x3));
LAYOUT(J3DIndTexOrderInfo, 0x4, F(mCoord, 0x0) F(mMap, 0x1) F(field_0x2, 0x2) F(field_0x3, 0x3));
LAYOUT(J3DIndTexMtxInfo, 0x1C, F(field_0x0, 0x0) F(field_0x18, 0x18));
LAYOUT(J3DIndTexCoordScaleInfo, 0x4, F(mScaleS, 0x0) F(mScaleT, 0x1) F(field_0x2, 0x2) F(field_0x3, 0x3));
LAYOUT(J3DIndTevStageInfo, 0xC, F(mIndStage, 0x0) F(mIndFormat, 0x1) F(mBiasSel, 0x2) F(mMtxSel, 0x3) F(mWrapS, 0x4)
       F(mWrapT, 0x5) F(mPrev, 0x6) F(mLod, 0x7) F(mAlphaSel, 0x8) F(pad, 0x9));
LAYOUT(J3DFogInfo, 0x2C, F(mType, 0x0) F(mAdjEnable, 0x1) F(mCenter, 0x2) F(mStartZ, 0x4) F(mEndZ, 0x8)
       F(mNearZ, 0xC) F(mFarZ, 0x10) F(mColor, 0x14) F(mFogAdjTable, 0x18));
LAYOUT(J3DAlphaCompInfo, 0x8, F(mComp0, 0x0) F(mRef0, 0x1) F(mOp, 0x2) F(mComp1, 0x3) F(mRef1, 0x4) F(field_0x5, 0x5)
       F(field_0x6, 0x6) F(field_0x7, 0x7));
LAYOUT(J3DBlendInfo, 0x4, F(mType, 0x0) F(mSrcFactor, 0x1) F(mDstFactor, 0x2) F(mOp, 0x3));
LAYOUT(J3DZModeInfo, 0x4, F(field_0x0, 0x0) F(field_0x1, 0x1) F(field_0x2, 0x2) F(pad, 0x3));
LAYOUT(J3DNBTScaleInfo, 0x10, F(mbHasScale, 0x0) F(mScale, 0x4));
LAYOUT(J3DCurrentMtxInfo, 0x8, F(mMtxIdxRegA, 0x0) F(mMtxIdxRegB, 0x4));
LAYOUT(J3DDisplayListInit, 0x8, F(mOffset, 0x0) F(field_0x4, 0x4));
LAYOUT(J3DPatchingInfo, 0x10, F(mMatColorOffset, 0x0) F(mColorChanOffset, 0x2) F(mTexMtxOffset, 0x4)
       F(mTexNoOffset, 0x6) F(mTevRegOffset, 0x8) F(mFogOffset, 0xA) F(field_0xc, 0xC));
LAYOUT(ResNTAB, 0x8, F(mEntryNum, 0x0) F(_2, 0x2) F(mEntries, 0x4));
LAYOUT(ResNTAB::Entry, 0x4, F(mKeyCode, 0x0) F(mOffs, 0x2));
LAYOUT(ResTIMG, 0x20, F(mFormat, 0x0) F(mTransparency, 0x1) F(mWidth, 0x2) F(mHeight, 0x4) F(mWrapS, 0x6)
       F(mWrapT, 0x7) F(mPaletteName, 0x8) F(mPaletteFormat, 0x9) F(mPaletteNum, 0xA) F(mPaletteDataOffset, 0xC)
       F(mMipmap, 0x10) F(mDoEdgeLod, 0x11) F(mBiasClamp, 0x12) F(mMaxAnisotropy, 0x13) F(mMinType, 0x14)
       F(mMagType, 0x15) F(mMinLod, 0x16) F(mMaxLod, 0x17) F(mImageNum, 0x18) F(_19, 0x19) F(mLodBias, 0x1A)
       F(mImageDataOffset, 0x1C));
LAYOUT(ResTLUT, 0x4, F(mFormat, 0x0) F(mTransparency, 0x1) F(mLutNum, 0x2));
LAYOUT(GXColor, 0x4, F(r, 0x0) F(g, 0x1) F(b, 0x2) F(a, 0x3));
LAYOUT(GXColorS10, 0x8, F(r, 0x0) F(g, 0x2) F(b, 0x4) F(a, 0x6));

// Model animation

LAYOUT(JUTDataFileHeader, 0x28, F(mMagic, 0x0) F(mType, 0x4) F(mFileSize, 0x8) F(mBlockNum, 0xC) F(_10, 0x10)
       F(mSeAnmOffset, 0x1C) F(mFirstBlock, 0x20));
LAYOUT(JUTDataBlockHeader, 0x8, F(mType, 0x0) F(mSize, 0x4));
LAYOUT(J3DAnmDataBlockHeader, 0x8, F(mType, 0x0) F(mNextOffset, 0x4));
LAYOUT(J3DAnmKeyTableBase, 0x6, F(mMaxFrame, 0x0) F(mOffset, 0x2) F(mType, 0x4));
LAYOUT(J3DAnmTransformFullData, 0x24, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(field_0xc, 0xC) F(field_0xe, 0xE) F(mTableOffset, 0x14) F(mScaleValOffset, 0x18) F(mRotValOffset, 0x1C)
       F(mTransValOffset, 0x20));
LAYOUT(J3DAnmTransformFullTable, 0xC, F(mScaleMaxFrame, 0x0) F(mScaleOffset, 0x2) F(mRotationMaxFrame, 0x4)
       F(mRotationOffset, 0x6) F(mTranslateMaxFrame, 0x8) F(mTranslateOffset, 0xA));
LAYOUT(J3DAnmTransformKeyData, 0x24, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(field_0xc, 0xC) F(field_0x10, 0x10) F(mTableOffset, 0x14) F(field_0x18, 0x18) F(field_0x1c, 0x1C)
       F(field_0x20, 0x20));
LAYOUT(J3DAnmTransformKeyTable, 0x12, F(mScaleInfo, 0x0) F(mRotationInfo, 0x6) F(mTranslateInfo, 0xC));
LAYOUT(J3DAnmColorFullData, 0x34, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xC)
       F(mUpdateMaterialNum, 0xE) F(field_0x10, 0x10) F(mTableOffset, 0x18) F(mUpdateMaterialIDOffset, 0x1C)
       F(mNameTabOffset, 0x20) F(mRValuesOffset, 0x24) F(mGValuesOffset, 0x28) F(mBValuesOffset, 0x2C)
       F(mAValuesOffset, 0x30));
LAYOUT(J3DAnmColorFullTable, 0x10, F(mRMaxFrame, 0x0) F(mROffset, 0x2) F(mGMaxFrame, 0x4) F(mGOffset, 0x6)
       F(mBMaxFrame, 0x8) F(mBOffset, 0xA) F(mAMaxFrame, 0xC) F(mAOffset, 0xE));
LAYOUT(J3DAnmColorKeyData, 0x34, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xC)
       F(mUpdateMaterialNum, 0xE) F(field_0x10, 0x10) F(field_0x12, 0x12) F(field_0x14, 0x14) F(field_0x16, 0x16)
       F(mTableOffset, 0x18) F(mUpdateMaterialIDOffset, 0x1C) F(mNameTabOffset, 0x20) F(mRValOffset, 0x24)
       F(mGValOffset, 0x28) F(mBValOffset, 0x2C) F(mAValOffset, 0x30));
LAYOUT(J3DAnmColorKeyTable, 0x18, F(mRInfo, 0x0) F(mGInfo, 0x6) F(mBInfo, 0xC) F(mAInfo, 0x12));
LAYOUT(J3DAnmTexPatternFullData, 0x20, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(field_0xc, 0xC) F(field_0xe, 0xE) F(mTableOffset, 0x10) F(mValuesOffset, 0x14)
       F(mUpdateMaterialIDOffset, 0x18) F(mNameTabOffset, 0x1C));
LAYOUT(J3DAnmTexPatternFullTable, 0x8, F(mMaxFrame, 0x0) F(mOffset, 0x2) F(mTexNo, 0x4) F(_6, 0x6));
LAYOUT(J3DAnmTextureSRTKeyData, 0x60, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(field_0xa, 0xA)
       F(field_0xc, 0xC) F(field_0xe, 0xE) F(field_0x10, 0x10) F(field_0x12, 0x12) F(mTableOffset, 0x14)
       F(mUpdateMatIDOffset, 0x18) F(mNameTab1Offset, 0x1C) F(mUpdateTexMtxIDOffset, 0x20) F(unkOffset, 0x24)
       F(mScaleValOffset, 0x28) F(mRotValOffset, 0x2C) F(mTransValOffset, 0x30) F(field_0x34, 0x34)
       F(field_0x36, 0x36) F(field_0x38, 0x38) F(field_0x3a, 0x3A) F(mInfoTable2Offset, 0x3C) F(field_0x40, 0x40)
       F(mNameTab2Offset, 0x44) F(field_0x48, 0x48) F(field_0x4c, 0x4C) F(field_0x50, 0x50) F(field_0x54, 0x54)
       F(field_0x58, 0x58) F(field_0x5c, 0x5C));
LAYOUT(J3DAnmTevRegKeyData, 0x58, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(mCRegUpdateMaterialNum, 0xC) F(mKRegUpdateMaterialNum, 0xE) F(field_0x10, 0x10) F(field_0x12, 0x12)
       F(field_0x14, 0x14) F(field_0x16, 0x16) F(field_0x18, 0x18) F(field_0x1a, 0x1A) F(field_0x1c, 0x1C)
       F(field_0x1e, 0x1E) F(mCRegTableOffset, 0x20) F(mKRegTableOffset, 0x24) F(mCRegUpdateMaterialIDOffset, 0x28)
       F(mKRegUpdateMaterialIDOffset, 0x2C) F(mCRegNameTabOffset, 0x30) F(mKRegNameTabOffset, 0x34)
       F(mCRValuesOffset, 0x38) F(mCGValuesOffset, 0x3C) F(mCBValuesOffset, 0x40) F(mCAValuesOffset, 0x44)
       F(mKRValuesOffset, 0x48) F(mKGValuesOffset, 0x4C) F(mKBValuesOffset, 0x50) F(mKAValuesOffset, 0x54));
LAYOUT(J3DAnmCRegKeyTable, 0x1C, F(mRTable, 0x0) F(mGTable, 0x6) F(mBTable, 0xC) F(mATable, 0x12) F(mColorId, 0x18)
       F(padding, 0x19));
LAYOUT(J3DAnmKRegKeyTable, 0x1C, F(mRTable, 0x0) F(mGTable, 0x6) F(mBTable, 0xC) F(mATable, 0x12) F(mColorId, 0x18)
       F(padding, 0x19));
LAYOUT(J3DAnmVisibilityFullData, 0x18, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(field_0xc, 0xC) F(field_0xe, 0xE) F(mTableOffset, 0x10) F(mValuesOffset, 0x14));
LAYOUT(J3DAnmVisibilityFullTable, 0x4, F(mMaxFrame, 0x0) F(mOffset, 0x2));
LAYOUT(J3DAnmVtxColorFullData, 0x40, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(mAnmTableNum, 0xC) F(field_0x10, 0x10) F(mTableOffsets, 0x18) F(mVtxColorIndexDataOffsets, 0x20)
       F(mVtxColorIndexPointerOffsets, 0x28) F(mRValuesOffset, 0x30) F(mGValuesOffset, 0x34) F(mBValuesOffset, 0x38)
       F(mAValuesOffset, 0x3C));
LAYOUT(J3DAnmVtxColorKeyData, 0x40, F(mHeader, 0x0) F(field_0x8, 0x8) F(field_0x9, 0x9) F(mFrameMax, 0xA)
       F(mAnmTableNum, 0xC) F(field_0x10, 0x10) F(mTableOffsets, 0x18) F(mVtxColoIndexDataOffset, 0x20)
       F(mVtxColoIndexPointerOffset, 0x28) F(mRValOffset, 0x30) F(mGValOffset, 0x34) F(mBValOffset, 0x38)
       F(mAValOffset, 0x3C));
LAYOUT(J3DAnmVtxColorIndexData, 0x8, F(mNum, 0x0) F(mpData, 0x4));
LAYOUT(J3DAnmClusterFullData, 0x18, F(mHeader, 0x0) F(field_0x8, 0x8) F(mFrameMax, 0xA) F(field_0xc, 0xC)
       F(mTableOffset, 0x10) F(mWeightOffset, 0x14));
LAYOUT(J3DAnmClusterFullTable, 0x4, F(mMaxFrame, 0x0) F(mOffset, 0x2));
LAYOUT(J3DAnmClusterKeyData, 0x18, F(mHeader, 0x0) F(field_0x8, 0x8) F(mFrameMax, 0xA) F(field_0xc, 0xC)
       F(mTableOffset, 0x10) F(mWeightOffset, 0x14));
LAYOUT(J3DAnmClusterKeyTable, 0x6, F(mWeightTable, 0x0));

// Particles

LAYOUT(JPABaseShapeData, 0x34, F(mMagic, 0x0) F(mSize, 0x4) F(mFlags, 0x8) F(mClrPrmAnmOffset, 0xC)
       F(mClrEnvAnmOffset, 0xE) F(mBaseSizeX, 0x10) F(mBaseSizeY, 0x14) F(mBlendModeCfg, 0x18)
       F(mAlphaCompareCfg, 0x1A) F(mAlphaRef0, 0x1B) F(mAlphaRef1, 0x1C) F(mZModeCfg, 0x1D) F(mTexFlg, 0x1E)
       F(mTexAnmNum, 0x1F) F(mTexIdx, 0x20) F(mClrFlg, 0x21) F(mClrPrmKeyNum, 0x22) F(mClrEnvKeyNum, 0x23)
       F(mClrAnmFrmMax, 0x24) F(mClrPrm, 0x26) F(mClrEnv, 0x2A) F(mAnmRndm, 0x2E) F(mClrAnmRndmMask, 0x2F)
       F(mTexAnmRndmMask, 0x30));
LAYOUT(JPAClrAnmKeyData, 0x6, F(index, 0x0) F(color, 0x2));
LAYOUT(JPAChildShapeData, 0x48, F(mMagic, 0x0) F(mSize, 0x4) F(mFlags, 0x8) F(mPosRndm, 0xC) F(mBaseVel, 0x10)
       F(mBaseVelRndm, 0x14) F(mVelInfRate, 0x18) F(mGravity, 0x1C) F(mScaleX, 0x20) F(mScaleY, 0x24)
       F(mInheritScale, 0x28) F(mInheritAlpha, 0x2C) F(mInheritRGB, 0x30) F(mPrmClr, 0x34) F(mEnvClr, 0x38)
       F(mTiming, 0x3C) F(mLife, 0x40) F(mRate, 0x42) F(mStep, 0x44) F(mTexIdx, 0x45) F(mRotSpeed, 0x46));
LAYOUT(JPADynamicsBlockData, 0x7C, F(mMagic, 0x0) F(mSize, 0x4) F(mFlags, 0x8) F(mResUserWork, 0xC)
       F(mEmitterScl, 0x10) F(mEmitterTrs, 0x1C) F(mEmitterDir, 0x28) F(mInitialVelOmni, 0x34)
       F(mInitialVelAxis, 0x38) F(mInitialVelRndm, 0x3C) F(mInitialVelDir, 0x40) F(mSpread, 0x44)
       F(mInitialVelRatio, 0x48) F(mRate, 0x4C) F(mRateRndm, 0x50) F(mLifeTimeRndm, 0x54) F(mVolumeSweep, 0x58)
       F(mVolumeMinRad, 0x5C) F(mAirResist, 0x60) F(mMoment, 0x64) F(mEmitterRot, 0x68) F(mMaxFrame, 0x6E)
       F(mStartFrame, 0x70) F(mLifeTime, 0x72) F(mVolumeSize, 0x74) F(mDivNumber, 0x76) F(mRateStep, 0x78));
LAYOUT(JPAExTexShapeData, 0x28, F(mMagic, 0x0) F(mSize, 0x4) F(mFlags, 0x8) F(mIndTexMtx, 0xC) F(mExpScale, 0x24)
       F(mIndTexIdx, 0x25) F(mSecTexIdx, 0x26));
LAYOUT(JPAExtraShapeData, 0x60, F(mMagic, 0x0) F(mSize, 0x4) F(mFlags, 0x8) F(mScaleInTiming, 0xC)
       F(mScaleOutTiming, 0x10) F(mScaleInValueX, 0x14) F(mScaleOutValueX, 0x18) F(mScaleInValueY, 0x1C)
       F(mScaleOutValueY, 0x20) F(mScaleOutRandom, 0x24) F(mScaleAnmCycleX, 0x28) F(mScaleAnmCycleY, 0x2A)
       F(mAlphaInTiming, 0x2C) F(mAlphaOutTiming, 0x30) F(mAlphaInValue, 0x34) F(mAlphaBaseValue, 0x38)
       F(mAlphaOutValue, 0x3C) F(mAlphaWaveFrequency, 0x40) F(mAlphaWaveRandom, 0x44) F(mAlphaWaveAmplitude, 0x48)
       F(mRotateAngle, 0x4C) F(mRotateAngleRandom, 0x50) F(mRotateSpeed, 0x54) F(mRotateSpeedRandom, 0x58)
       F(mRotateDirection, 0x5C));
LAYOUT(JPAFieldBlockData, 0x44, F(mMagic, 0x0) F(mSize, 0x4) F(mFlags, 0x8) F(mPos, 0xC) F(mDir, 0x18) F(mMag, 0x24)
       F(mMagRndm, 0x28) F(mVal1, 0x2C) F(mFadeInTime, 0x30) F(mFadeOutTime, 0x34) F(mEnTime, 0x38) F(mDisTime, 0x3C)
       F(mCycle, 0x40));
LAYOUT(JPATextureData, 0x40, F(field_0x00, 0x0) F(mName, 0xC) F(mResTIMG, 0x20));

// Layouts and fonts

LAYOUT(nw4r::ut::BinaryFileHeader, 0x10, F(signature, 0x0) F(byteOrder, 0x4) F(version, 0x6) F(fileSize, 0x8)
       F(headerSize, 0xC) F(dataBlocks, 0xE));
LAYOUT(nw4r::ut::BinaryBlockHeader, 0x8, F(kind, 0x0) F(size, 0x4));
LAYOUT(nw4r::ut::FontInformation, 0x18, F(fontType, 0x0) F(linefeed, 0x1) F(alterCharIndex, 0x2) F(defaultWidth, 0x4)
       F(encoding, 0x7) F(pGlyph, 0x8) F(pWidth, 0xC) F(pMap, 0x10) F(height, 0x14) F(width, 0x15) F(ascent, 0x16)
       F(padding_, 0x17));
LAYOUT(nw4r::ut::CharWidths, 0x3, F(left, 0x0) F(glyphWidth, 0x1) F(charWidth, 0x2));
LAYOUT(nw4r::ut::FontTextureGlyph, 0x18, F(cellWidth, 0x0) F(cellHeight, 0x1) F(baselinePos, 0x2)
       F(maxCharWidth, 0x3) F(sheetSize, 0x4) F(sheetNum, 0x8) F(sheetFormat, 0xA) F(sheetRow, 0xC) F(sheetLine, 0xE)
       F(sheetWidth, 0x10) F(sheetHeight, 0x12) F(sheetImage, 0x14));
LAYOUT(nw4r::ut::FontWidth, 0x8, F(indexBegin, 0x0) F(indexEnd, 0x2) F(pNext, 0x4) F(widthTable, 0x8));
LAYOUT(nw4r::ut::FontCodeMap, 0xC, F(ccodeBegin, 0x0) F(ccodeEnd, 0x2) F(mappingMethod, 0x4) F(reserved, 0x6)
       F(pNext, 0x8) F(mapInfo, 0xC));
LAYOUT(nw4r::lyt::res::BinaryFileHeader, 0x10, F(signature, 0x0) F(byteOrder, 0x4) F(version, 0x6) F(fileSize, 0x8)
       F(headerSize, 0xC) F(dataBlocks, 0xE));
LAYOUT(nw4r::lyt::res::DataBlockHeader, 0x8, F(kind, 0x0) F(size, 0x4));
LAYOUT(nw4r::lyt::res::Layout, 0x14, F(blockHeader, 0x0) F(originType, 0x8) F(padding, 0x9) F(layoutSize, 0xC));
LAYOUT(nw4r::lyt::res::FontList, 0xC, F(blockHeader, 0x0) F(fontNum, 0x8) F(padding, 0xA));
LAYOUT(nw4r::lyt::res::Font, 0x8, F(nameStrOffset, 0x0) F(type, 0x4) F(padding, 0x5));
LAYOUT(nw4r::lyt::res::TextureList, 0xC, F(blockHeader, 0x0) F(texNum, 0x8) F(padding, 0xA));
LAYOUT(nw4r::lyt::res::Texture, 0x8, F(nameStrOffset, 0x0) F(type, 0x4) F(padding, 0x5));
LAYOUT(nw4r::lyt::res::MaterialList, 0xC, F(blockHeader, 0x0) F(materialNum, 0x8) F(padding, 0xA));
LAYOUT(nw4r::lyt::res::Material, 0x40, F(name, 0x0) F(tevCols, 0x14) F(tevKCols, 0x2C) F(resNum, 0x3C));
LAYOUT(nw4r::lyt::res::MaterialResourceNum, 0x4, F(bits, 0x0));
LAYOUT(nw4r::lyt::res::TexMap, 0x4, F(texIdx, 0x0) F(wrapSflt, 0x2) F(wrapTflt, 0x3));
LAYOUT(nw4r::lyt::res::Pane, 0x4C, F(blockHeader, 0x0) F(flag, 0x8) F(basePosition, 0x9) F(alpha, 0xA)
       F(padding, 0xB) F(name, 0xC) F(userData, 0x1C) F(translate, 0x24) F(rotate, 0x30) F(scale, 0x3C) F(size, 0x44));
LAYOUT(nw4r::lyt::res::Picture, 0x60, F(vtxCols, 0x4C) F(materialIdx, 0x5C) F(texCoordNum, 0x5E) F(padding, 0x5F));
LAYOUT(nw4r::lyt::res::TextBox, 0x74, F(textBufBytes, 0x4C) F(textStrBytes, 0x4E) F(materialIdx, 0x50)
       F(fontIdx, 0x52) F(textPosition, 0x54) F(textAlignment, 0x55) F(padding, 0x56) F(textStrOffset, 0x58)
       F(textCols, 0x5C) F(fontSize, 0x64) F(charSpace, 0x6C) F(lineSpace, 0x70));
LAYOUT(nw4r::lyt::res::Window, 0x68, F(inflation, 0x4C) F(frameNum, 0x5C) F(padding1, 0x5D) F(padding2, 0x5E)
       F(padding3, 0x5F) F(contentOffset, 0x60) F(frameOffsetTableOffset, 0x64));
LAYOUT(nw4r::lyt::res::WindowContent, 0x14, F(vtxCols, 0x0) F(materialIdx, 0x10) F(texCoordNum, 0x12)
       F(padding, 0x13));
LAYOUT(nw4r::lyt::res::WindowFrame, 0x4, F(materialIdx, 0x0) F(textureFlip, 0x2) F(padding1, 0x3));
LAYOUT(nw4r::lyt::res::Bounding, 0x4C,);
LAYOUT(nw4r::lyt::res::Group, 0x1C, F(blockHeader, 0x0) F(name, 0x8) F(paneNum, 0x18) F(padding, 0x1A));
LAYOUT(nw4r::lyt::res::ExtUserDataList, 0xC, F(blockHeader, 0x0) F(num, 0x8) F(padding, 0xA));
LAYOUT(nw4r::lyt::res::AnimationTagBlock, 0x1C, F(blockHeader, 0x0) F(tagOrder, 0x8) F(groupNum, 0xA)
       F(nameOffset, 0xC) F(groupsOffset, 0x10) F(startFrame, 0x14) F(endFrame, 0x16) F(flag, 0x18) F(padding, 0x19));
LAYOUT(nw4r::lyt::res::AnimationShareBlock, 0x10, F(blockHeader, 0x0) F(animShareInfoOffset, 0x8) F(shareNum, 0xC)
       F(padding, 0xE));
LAYOUT(nw4r::lyt::res::AnimationBlock, 0x14, F(blockHeader, 0x0) F(frameSize, 0x8) F(loop, 0xA) F(padding1, 0xB)
       F(fileNum, 0xC) F(animContNum, 0xE) F(animContOffsetsOffset, 0x10));
LAYOUT(nw4r::lyt::res::AnimationContent, 0x18, F(name, 0x0) F(num, 0x14) F(type, 0x15) F(padding, 0x16));
LAYOUT(nw4r::lyt::res::AnimationInfo, 0x8, F(kind, 0x0) F(num, 0x4) F(padding, 0x5));
LAYOUT(nw4r::lyt::res::AnimationTarget, 0xC, F(id, 0x0) F(target, 0x1) F(curveType, 0x2) F(padding1, 0x3)
       F(keyNum, 0x4) F(padding2, 0x6) F(keysOffset, 0x8));
LAYOUT(nw4r::lyt::res::HermiteKey, 0xC, F(frame, 0x0) F(value, 0x4) F(slope, 0x8));
LAYOUT(nw4r::lyt::res::StepKey, 0x8, F(frame, 0x0) F(value, 0x4) F(pad, 0x6));
LAYOUT(nw4r::lyt::AlphaCompare, 0x4, F(comp, 0x0) F(op, 0x1) F(ref0, 0x2) F(ref1, 0x3));
LAYOUT(nw4r::lyt::BlendMode, 0x4, F(type, 0x0) F(srcFactor, 0x1) F(dstFactor, 0x2) F(op, 0x3));
LAYOUT(nw4r::lyt::ChanCtrl, 0x4, F(matSrcCol, 0x0) F(matSrcAlp, 0x1) F(reserve1, 0x2) F(reserve2, 0x3));
LAYOUT(nw4r::lyt::IndirectStage, 0x4, F(texCoordGen, 0x0) F(texMap, 0x1) F(scaleS, 0x2) F(scaleT, 0x3));
LAYOUT(nw4r::lyt::TevStage, 0x10, F(texCoordGen, 0x0) F(colChan, 0x1) F(texMap, 0x2) F(swapSel, 0x3) F(colIn, 0x4)
       F(alpIn, 0x8) F(indStage, 0xC) F(indBiMt, 0xD) F(indWrap, 0xE) F(indFoAdUtAl, 0xF));
LAYOUT(nw4r::lyt::TevSwapMode, 0x1, F(swap, 0x0));
LAYOUT(nw4r::lyt::TexCoordGen, 0x4, F(texGenType, 0x0) F(texGenSrc, 0x1) F(texMtx, 0x2) F(reserve, 0x3));
LAYOUT(nw4r::lyt::TexSRT, 0x14, F(translate, 0x0) F(rotate, 0x8) F(scale, 0xC));
LAYOUT(TPLHeader, 0x24, F(height, 0x0) F(width, 0x2) F(format, 0x4) F(data, 0x8) F(wrapS, 0xC) F(wrapT, 0x10)
       F(minFilter, 0x14) F(magFilter, 0x18) F(LODBias, 0x1C) F(edgeLODEnable, 0x20) F(minLOD, 0x21) F(maxLOD, 0x22)
       F(unpacked, 0x23));
LAYOUT(TPLClutHeader, 0xC, F(numEntries, 0x0) F(unpacked, 0x2) F(format, 0x4) F(data, 0x8));
LAYOUT(TPLDescriptor, 0x8, F(textureHeader, 0x0) F(CLUTHeader, 0x4));
LAYOUT(TPLPalette, 0xC, F(versionNumber, 0x0) F(numDescriptors, 0x4) F(descriptorArray, 0x8));

// Sound

LAYOUT(JASBNKParser::TFileHeader, 0x10, F(id, 0x0) F(mSize, 0x4) F(_08, 0x8) F(mVersion, 0xC));
LAYOUT(JASBNKParser::Ver0::THeader, 0x3E4, F(field_0x0, 0x0) F(mOffsets, 0x20));
LAYOUT(JASBNKParser::Ver0::TOffsetData, 0x3C4, F(field_0x20, 0x0) F(mInstOffset, 0x4) F(field_0x204, 0x204)
       F(mPercOffset, 0x394));
LAYOUT(JASBNKParser::Ver0::TInst, 0x2C, F(field_0x0, 0x0) F(mVolume, 0x8) F(mPitch, 0xC) F(mOscOffset, 0x10)
       F(mRandOffset, 0x18) F(mSenseOffset, 0x20) F(mKeyRegionCount, 0x28) F(mKeymapOffset, 0x2C));
LAYOUT(JASBNKParser::Ver0::TKeymap, 0x8, F(mHighKey, 0x0) F(mVeloRegionCount, 0x4) F(mVmapOffset, 0x8));
LAYOUT(JASBNKParser::Ver0::TVmap, 0x10, F(_0, 0x0) F(_4, 0x4) F(mVolume, 0x8) F(mPitch, 0xC));
LAYOUT(JASBNKParser::Ver0::TOsc, 0x18, F(mTarget, 0x0) F(field_0x4, 0x4) F(mPointOffset, 0x8) F(field_0xc, 0xC)
       F(mScale, 0x10) F(field_0x14, 0x14));
LAYOUT(JASBNKParser::Ver0::TRandEffect, 0xC, F(mType, 0x0) F(mBaseValue, 0x4) F(mRange, 0x8));
LAYOUT(JASBNKParser::Ver0::TSenseEffect, 0xC, F(mType, 0x0) F(mSenseType, 0x1) F(mMaxPoint, 0x2) F(mStartLvl, 0x4)
       F(mEndLvl, 0x8));
LAYOUT(JASBNKParser::Ver0::TPerc, 0x408, F(mMagic, 0x0) F(_4, 0x4) F(mPmapOffset, 0x88) F(mPan, 0x288)
       F(mRelease, 0x308));
LAYOUT(JASBNKParser::Ver0::TPmap, 0x14, F(mVolume, 0x0) F(mPitch, 0x4) F(mRandOffset, 0x8) F(mVeloRegionCount, 0x10)
       F(mVmapOffset, 0x14));
LAYOUT(JASBNKParser::Ver1::TChunk, 0x8, F(mID, 0x0) F(mSize, 0x4));
LAYOUT(JASBNKParser::Ver1::TEnvtChunk, 0x8, F(mData, 0x8));
LAYOUT(JASBNKParser::Ver1::TOscChunk, 0xC, F(mCount, 0x8) F(mOsc, 0xC));
LAYOUT(JASBNKParser::Ver1::TListChunk, 0xC, F(count, 0x8) F(mOffsets, 0xC));
LAYOUT(JASBNKParser::Ver1::TOsc, 0x1C, F(id, 0x0) F(mTarget, 0x4) F(_08, 0x8) F(mTableOffset, 0xC) F(_10, 0x10)
       F(mScale, 0x14) F(_18, 0x18));
LAYOUT(JASBNKParser::Ver1::TInstData, 0x8, F(mVolume, 0x0) F(mPitch, 0x4));
LAYOUT(JASBNKParser::Ver1::TPercData, 0x10, F(mVolume, 0x0) F(mPitch, 0x4) F(mPan, 0x8) F(mRelease, 0xA)
       F(field_0xc, 0xC));
LAYOUT(JASBNKParser::Ver1::TRandData, 0xC, F(mType, 0x0) F(mBase, 0x4) F(mRange, 0x8));
LAYOUT(JASBNKParser::Ver1::TSenseData, 0xC, F(mType, 0x0) F(mSenseType, 0x1) F(mMaxPoint, 0x2) F(mStartLvl, 0x4)
       F(mEndLvl, 0x8));
LAYOUT(JASBNKParser::Ver1::TVeloData, 0x10, F(_0, 0x0) F(_4, 0x4) F(mVolume, 0x8) F(mPitch, 0xC));
LAYOUT(JASOscillator::Point, 0x6, F(_0, 0x0) F(_2, 0x2) F(_4, 0x4));
LAYOUT(JASWSParser::THeader, 0x18, F(mMagic, 0x0) F(mSize, 0x4) F(mId, 0x8) F(mWaveTableSize, 0xC)
       F(mArchiveBankOffset, 0x10) F(mCtrlGroupOffset, 0x14));
LAYOUT(JASWSParser::TWaveArchiveBank, 0x8, F(mMagic, 0x0) F(mWaveGroupCount, 0x4) F(mArchiveOffsets, 0x8));
LAYOUT(JASWSParser::TWaveArchive, 0x74, F(mFileName, 0x0) F(mWaveCount, 0x70) F(mWaveOffsets, 0x74));
LAYOUT(JASWSParser::TWave, 0x24, F(_00, 0x0) F(mFormat, 0x1) F(mBaseKey, 0x2) F(mSampleRate, 0x4)
       F(mAWStartOffs, 0x8) F(mAWLength, 0xC) F(mLoopFlags, 0x10) F(mSampleLoopStart, 0x14) F(mSampleLoopEnd, 0x18)
       F(mSampleCount, 0x1C) F(mpLastSample, 0x20) F(mpPenultSample, 0x22));
LAYOUT(JASWSParser::TCtrlGroup, 0xC, F(mMagic, 0x0) F(_04, 0x4) F(mGroupCount, 0x8) F(mCtrlSceneOffsets, 0xC));
LAYOUT(JASWSParser::TCtrlScene, 0x10, F(mMagic, 0x0) F(_04, 0x4) F(mCtrlOffset, 0xC));
LAYOUT(JASWSParser::TCtrl, 0x8, F(mMagic, 0x0) F(mWaveCount, 0x4) F(mCtrlWaveOffsets, 0x8));
LAYOUT(JASWSParser::TCtrlWave, 0x4, F(mWaveGroupId, 0x0) F(mData, 0x0) F(mWaveId, 0x2));
LAYOUT(JASAramStream::Header, 0x40, F(tag, 0x0) F(_4, 0x4) F(format, 0x9) F(bits, 0xA) F(channels, 0xC) F(loop, 0xE)
       F(_10, 0x10) F(_14, 0x14) F(loop_start, 0x18) F(loop_end, 0x1C) F(block_size, 0x20) F(_24, 0x24) F(_28, 0x28)
       F(_29, 0x29));
LAYOUT(JASAramStream::BlockHeader, 0x20, F(tag, 0x0) F(_4, 0x4) F(_8, 0x8));
LAYOUT(JAUSoundTableRoot, 0x4, F(mSectionNumber, 0x0) F(mSectionOffsets, 0x4));
LAYOUT(JAUSoundTableSection, 0x4, F(mNumGroups, 0x0) F(mGroupOffsets, 0x4));
LAYOUT(JAUSoundTableGroup, 0x8, F(mNumItems, 0x0) F(mGlobalOffset, 0x4) F(mItemOffsets, 0x8));
LAYOUT(JAUSoundTableItem, 0x4, F(mPriority, 0x0) F(mVolume, 0x1) F(mResourceId, 0x2) F(_4, 0x4));
LAYOUT(JAUSoundTableSe, 0x6, F(mPriority, 0x0) F(mVolume, 0x1) F(mAudibleSw, 0x2) F(mSoundSw, 0x4));
LAYOUT(JAUSoundTableBgm, 0x8, F(mPriority, 0x0) F(mVolume, 0x1) F(mResourceId, 0x2) F(mChordResId, 0x4)
       F(mSoundSw, 0x6));
LAYOUT(JAUSoundTableStream, 0x8, F(mPriority, 0x0) F(mVolume, 0x1) F(mChannelCtrl, 0x2) F(mStreamFileNameOffset, 0x4));
LAYOUT(JAUSoundNameTableRoot, 0x4, F(mSectionNumber, 0x0) F(mSectionOffsets, 0x4));
LAYOUT(JAUSoundNameTableSection, 0x8, F(mNumGroups, 0x0) F(mGlobalOffset, 0x4) F(mGroupOffsets, 0x8));
LAYOUT(JAUSoundNameTableGroup, 0x8, F(mNumItems, 0x0) F(mCategoryNameOffset, 0x4) F(mItemOffsets, 0x8));
LAYOUT(BinaryStreamFileTable, 0x8, F(mIdentifier, 0x0) F(mNumFiles, 0x4) F(mFilePathOffsets, 0x8));
LAYOUT(JAUSeqCollectionData, 0xC, F(magic, 0x0) F(mGroupNum, 0x2) F(mFileSize, 0x4) F(mSoundTableOffsets, 0x8));
LAYOUT(JAUSeqCollectionSoundTable, 0x4, F(mWaveNum, 0x0) F(mWaveSeqOffsets, 0x4));
LAYOUT(JAUSoundAnimation, 0x28, F(mNumSounds, 0x0) F(mControl, 0x4) F(mSounds, 0x8));
LAYOUT(JAUSoundAnimationSound, 0x20, F(mSoundID, 0x0) F(mNoteOnTime, 0x4) F(mNoteOffTime, 0x8) F(mBasePitch, 0xC)
       F(mFlags, 0x10) F(mBaseVolume, 0x14) F(mPitchDelta, 0x15) F(mPlayTime, 0x16) F(mBasePan, 0x17)
       F(mVolumeDelta, 0x18) F(mRepeatInterval, 0x19) F(_1A, 0x1A) F(_1C, 0x1C));
LAYOUT(RemixNoteData, 0x10, F(_0, 0x0) F(_4, 0x4) F(_8, 0x8) F(_C, 0xC));
LAYOUT(RemixNoteTrackData, 0x8, F(_0, 0x0) F(_4, 0x4));
LAYOUT(RemixNoteGroupData, 0x14, F(mIndex, 0x0) F(mTrackCount, 0x4) F(mNoteCount, 0x8) F(_C, 0xC)
       F(mRemixTracks, 0x10));
LAYOUT(AudMeTable, 0x8, F(mNumEntries, 0x0) F(mSeqStartPos, 0x4));
LAYOUT(AudMePlayingParams, 0x8, F(mPriority, 0x0) F(mChordVolume, 0x1) F(_2, 0x2) F(_3, 0x3) F(_4, 0x4) F(_6, 0x6)
       F(_7, 0x7));
LAYOUT(AudChordData, 0x8, F(mBass, 0x0) F(mChordTone, 0x1) F(mAddNote, 0x5));
LAYOUT(AudScaleData, 0x8, F(up, 0x0) F(down, 0x4));
LAYOUT(SpkParameters, 0x8, F(mWaveID, 0x0) F(_2, 0x2) F(mVolume, 0x3) F(mReleaseTime, 0x4) F(_padding, 0x6));
LAYOUT(SpkFile, 0x10, F(count, 0x0) F(parametersOffset, 0x4) F(namesOffset, 0x8) F(initialized, 0xC));
LAYOUT(WaveData, 0xC, F(mSize, 0x0) F(mLoopStartPos, 0x4) F(mLoopEndPos, 0x8) F(mWave, 0xC));

// Saves: written by the game itself, so only the layout has to stay the same between versions

LAYOUT(SaveDataFileHeader, 0x10, F(mCheckSum, 0x0) F(mVersion, 0x4) F(mUserFileInfoNum, 0x8) F(mFileSize, 0xC));
LAYOUT(SaveDataFileInfo, 0x10, F(mName, 0x0) F(mOffset, 0xC));
LAYOUT(SaveDataFile, 0x20, F(mHeader, 0x0) F(mInfo, 0x10));
LAYOUT(BinaryDataChunkHolderChunkData, 0x10, F(mSignature, 0x0) F(mHash, 0x4) F(mChunkSize, 0x8) F(mData, 0xC));

// Archives: the list the prep tool writes instead of RARC (docs/prep-tool.md, "Archives"). Nothing reads it yet.
// S06 should move these to the header it reads them with.

struct ArchiveList {
    char magic[4];
    u16 version;
    u16 folder_count;
    u16 entry_count;
    u16 part_count;
    u32 names_size;
    u32 sectors;
    u32 root_name;
    u32 cpu_size;
    u32 gpu_size;
};
LAYOUT(ArchiveList, 32, F(names_size, 0x0C) F(gpu_size, 0x1C));

struct ArchiveFolder {
    u32 tag;
    u16 first_entry;
    u16 entry_count;
    u16 wii_count;
    u16 reserved;
};
LAYOUT(ArchiveFolder, 12, F(wii_count, 0x08));

struct ArchiveEntry {
    u32 name_hash;
    u32 name;
    u32 size;
    union {
        u32 sector;
        void* address;
    } data;
    u16 id;
    u8 attr;
    u8 flags;
};
LAYOUT(ArchiveEntry, 20, F(data, 0x0C) F(id, 0x10) F(flags, 0x13));

// Alignment and member types the layouts above lean on. Some x86 targets align 8-byte types to 4.

struct EightByteAlignment {
    char c;
    long long i;
    char d;
    double f;
};
SIZE(EightByteAlignment, 32);
static_assert(sizeof(bool) == 1 && alignof(bool) == 1, "bool is one byte");
static_assert(sizeof(GXTexFmt) == 4 && sizeof(wchar_t) == 2, "enums are 4 bytes, wchar_t is 2");

// A derived type may start inside its base's padding with clang, and may not with Metrowerks. No base of a type
// from the pack has any: these fill their last word.
static_assert(__builtin_offsetof(J3DDrawBlock, mMtxNum) == sizeof(J3DModelBlock));
static_assert(__builtin_offsetof(nw4r::lyt::res::Picture, vtxCols) == sizeof(nw4r::lyt::res::Pane));
static_assert(__builtin_offsetof(JASBNKParser::Ver1::TListChunk, count) == sizeof(JASBNKParser::Ver1::TChunk));

// Microsoft's bit-field layout is on (this target's default): a field of another type starts a new unit. Of all the
// game's types only Metrowerks' FILE would differ, and RXDK's headers expect it.
struct MicrosoftBitFields {
    u8 a : 1;
    u32 b : 1;
};
SIZE(MicrosoftBitFields, 8);

// A sound ID is one number, 0xSSGGWWWW, that the game also takes apart by name.
LAYOUT(JAISoundID, 4, F(mID.info.waveID, 0) F(mID.info.type.value, 2) F(mID.info.type.parts.groupID, 2)
       F(mID.info.type.parts.sectionID, 3));

static_assert(sizeof(JUtility::TColor) == 4 && sizeof(nw4r::ut::Color) == 4 && sizeof(Color8) == 4);

}  // namespace

// What a static_assert can't reach: this clang doesn't look at bit fields through a cast in constant expressions. So
// the optimizer works these out instead, and a wrong one leaves a call that fails the build. Without -O there is no
// check. The function comes out empty and the linker drops it.
#ifdef __OPTIMIZE__

[[gnu::error("names and whole words no longer pick the same bits as on the Wii")]] void gxb_bits_moved();
#define CHECK(test)                                                                                                    \
    if (!(test))                                                                                                       \
    gxb_bits_moved()

void gxb_layout_asserts() {
    // Bit fields that are also read as a whole.
    decltype(RushEndInfo::mFlags) rush{};
    rush._0 = 1;
    rush.mDamageType = 2;
    rush._8 = 3;
    CHECK(__builtin_bit_cast(u32, rush) == 0x12000003);

    u8 bytes = 0x80;
    auto& binder = reinterpret_cast< decltype(Binder::_1EC)& >(bytes);
    CHECK(binder._0 && !binder._1 && !binder._2 && !binder._3 && !binder._4 && !binder._5);
    bytes = 0x20;
    CHECK(!binder._0 && !binder._1 && binder._2 && !binder._3 && !binder._4 && !binder._5);
    bytes = 0x04;
    CHECK(!binder._0 && !binder._1 && !binder._2 && !binder._3 && !binder._4 && binder._5);

    JASChannel::MixConfig mix;
    mix.whole = 0x352;
    CHECK(mix.upper == 3 && mix.lower0 == 5 && mix.lower1 == 2);

    JAISoundID sound(0x01020304);
    CHECK(sound.getSectionID() == 1 && sound.getGroupID() == 2 && sound.getWaveID() == 0x304);

    JAUAudibleParam audible(0x5030, 0);
    CHECK(audible.getDoppler() == 5 && audible.calcDoppler() && audible.getVolDistBit() == 8);

    // Colors are the other way round: always bytes r, g, b, a in memory, and 0xRRGGBBAA as a number.
    GXColor bytewise = {1, 2, 3, 4};
    JUtility::TColor jut(0x01020304);
    CHECK(jut.r == 1 && jut.a == 4 && u32(jut) == 0x01020304);
    CHECK(JUtility::TColor(bytewise).toUInt32() == 0x01020304);
    nw4r::ut::Color ut(0x01020304);
    CHECK(ut.r == 1 && ut.a == 4 && u32(ut) == 0x01020304);
    CHECK(u32(nw4r::ut::Color(bytewise)) == 0x01020304);
    Color8 color(u32(0x01020304));
    CHECK(color.r == 1 && color.a == 4 && u32(color) == 0x01020304);
    CHECK(u32(Color8(1, 2, 3, 4)) == 0x01020304);

    // Sequences are the one kind of file that stays big-endian.
    u8 sequence[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    alignas(4) u8 storage[2][sizeof(JASSeqReader)];  // constructors are in other files
    auto& reader = reinterpret_cast< JASSeqReader& >(storage[0]);
    reader.mSeqBuff = reader.mSeqCursor = sequence;
    CHECK(reader.get16(1) == 0x0203 && reader.get24(1) == 0x020304 && reader.get32(1) == 0x02030405);
    CHECK(reader.read24() == 0x010203 && reader.read16() == 0x0405 && reader.readByte() == 6);
    static_assert(sizeof(AudMeSeqReader) <= sizeof(JASSeqReader));
    auto& rhythm = reinterpret_cast< AudMeSeqReader& >(storage[1]);
    rhythm.mSeqBuff = rhythm.mSeqCursor = sequence;
    CHECK(rhythm.get16(1) == 0x0203 && rhythm.get24(1) == 0x020304 && rhythm.get32(1) == 0x02030405);
    CHECK(rhythm.read24() == 0x010203 && rhythm.read16() == 0x0405);

    // A yes-or-no column in a table: only its own bytes count.
    struct {
        JMapData head;
        JMapItem item;
        u8 row[4];
    } table = {{1, 1, sizeof(JMapData) + sizeof(JMapItem), 4}, {0, 0xFFFFFFFF, 1, 0, JMAP_VALUE_TYPE_BYTE},
               {0xFF, 0, 0xFF, 0xFF}};
    alignas(4) u8 info_storage[sizeof(JMapInfo)];
    auto& info = reinterpret_cast< JMapInfo& >(info_storage);
    info.mData = reinterpret_cast< const JMapData* >(&table);
    bool value = true;
    info.getValueFast(0, 0, &value);
    CHECK(!value);
    table.row[1] = 0x10;
    info.getValueFast(0, 0, &value);
    CHECK(value);
}

#endif
#endif
