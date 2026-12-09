// Copyright 派戸 2026 All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"

class UAnimSequence;

struct FAMAPVideoInfo
{
	int32 Width = 0;
	int32 Height = 0;
	double Fps = 0.0;
	double DurationSeconds = 0.0;
	FString Codec;
	bool bHasAudio = false;
	FString AudioInfo;
};

struct FAMAPMarkerlessPluginState
{
	FString Name;
	FString Friendly;
	bool bInstalled = false;
	bool bEnabled = false;
};

struct FAMAPHardwareInfo
{
	int32 TotalCpuThreads = 1;
	int32 TotalRamMB = 0;
	int32 UsedRamMB = 0;
	int32 ProcessRamMB = 0;
	int32 TotalCommitMB = 0;
	int32 UsedCommitMB = 0;
	int32 TotalVramMB = 0;
	int32 UsedVramMB = 0;
};

struct FAMAPResourceLimits
{
	int32 MaxCpuThreads = 0;
	int32 MaxRamMB = 0;
	int32 MaxVramMB = 0;
	double StartSeconds = 0.0;
	double EndSeconds = 0.0;
};

class IAMAPMetaHumanMocapModule : public IModuleInterface
{
public:
	virtual bool ProbeVideo(const FString& VideoPath, FAMAPVideoInfo& OutInfo, FString& OutError) = 0;
	virtual bool IngestVideoToFolder(const FString& VideoPath, double Fps, const FString& OutFolder,
		const FString& BaseName, int32& OutNumFrames, FString& OutCaptureDataPath,
		FString& OutImageSourcePath, FString& OutSoundWavePath, FString& OutError) = 0;

	virtual bool IngestMediaToFolder(
		const FString& ImageSequenceDir,
		const FString& WavPath,
		double Fps,
		int32 NumFrames,
		const FString& OutFolder,
		const FString& BaseName,
		FString& OutCaptureDataPath,
		FString& OutImageSourcePath,
		FString& OutSoundWavePath,
		FString& OutError) = 0;

	virtual bool PreparePerformance(
		const FString& CaptureDataPath,
		const FString& OutFolder,
		const FString& BaseName,
		int32 NumFrames,
		bool bFaceTracking,
		bool bFootLocking,
		bool bAutoBodyHeight,
		float BodyHeightCm,
		const FString& PreviewObjectPath,
		FString& OutPerformancePath,
		FString& OutPreviewObjectPath,
		FString& OutError) = 0;

	virtual UAnimSequence* ProcessPerformance(
		const FString& PerformancePath,
		const FString& OutFolder,
		const FString& BaseName,
		bool bFaceTracking,
		FString& OutMeshPath,
		FString& OutAnimPath,
		FString& OutError) = 0;

	virtual void GetProcessingProgress(int32& OutCurrentFrame, int32& OutTotalFrames) const = 0;

	virtual UAnimSequence* MarkerlessCaptureToFolder(
		const FString& ImageSequenceDir,
		const FString& WavPath,
		double Fps,
		int32 NumFrames,
		const FString& OutFolder,
		const FString& BaseName,
		bool bFaceTracking,
		bool bFootLocking,
		bool bAutoBodyHeight,
		float BodyHeightCm,
		FString& OutPerformancePath,
		FString& OutMeshPath,
		FString& OutError) = 0;
};
