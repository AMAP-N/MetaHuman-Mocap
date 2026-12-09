// Copyright 派戸 2026 All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "AMAP_MetaHumanMocapInterface.h"

namespace AMAPMetaHumanMocap
{
	METAHUMANMOCAP_API void QueryHardwareInfo(FAMAPHardwareInfo& OutInfo);
	METAHUMANMOCAP_API FAMAPResourceLimits MakeDefaultResourceLimits();
	METAHUMANMOCAP_API void SetResourceLimits(const FAMAPResourceLimits& InLimits);
	METAHUMANMOCAP_API FAMAPResourceLimits GetResourceLimits();
	METAHUMANMOCAP_API void BeginResourceEnforcement();
	METAHUMANMOCAP_API void RefreshResourceEnforcement();
	METAHUMANMOCAP_API void EndResourceEnforcement();

	METAHUMANMOCAP_API bool ProbeVideo(const FString& VideoPath, FAMAPVideoInfo& OutInfo, FString& OutError);
	METAHUMANMOCAP_API bool ExtractVideoToDisk(const FString& VideoPath, double Fps,
		FString& OutWorkDir, FString& OutFramesDir, FString& OutWavPath, int32& OutNumFrames, FString& OutError);
	METAHUMANMOCAP_API void CancelVideoExtract();
	METAHUMANMOCAP_API bool IngestVideoToFolder(const FString& VideoPath, double Fps,
		const FString& OutFolder, const FString& BaseName, int32& OutNumFrames,
		FString& OutCaptureDataPath, FString& OutImageSourcePath, FString& OutSoundWavePath, FString& OutError);
	METAHUMANMOCAP_API void GetVideoIngestProgress(int32& OutCurrentFrame, int32& OutTotalFrames);

	METAHUMANMOCAP_API bool IngestMediaToFolder(
		const FString& ImageSequenceDir,
		const FString& WavPath,
		double Fps,
		int32 NumFrames,
		const FString& OutFolder,
		const FString& BaseName,
		FString& OutCaptureDataPath,
		FString& OutImageSourcePath,
		FString& OutSoundWavePath,
		FString& OutError,
		bool bUseFrameSequenceDirectly = false);

	METAHUMANMOCAP_API bool PreparePerformance(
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
		FString& OutError);

	METAHUMANMOCAP_API UAnimSequence* ProcessPerformance(
		const FString& PerformancePath,
		const FString& OutFolder,
		const FString& BaseName,
		bool bFaceTracking,
		FString& OutMeshPath,
		FString& OutAnimPath,
		FString& OutError);

	METAHUMANMOCAP_API bool StartProcessPerformanceAsync(const FString& PerformancePath, FString& OutError);
	METAHUMANMOCAP_API bool PollProcessPerformanceAsync(bool& OutFinished, bool& OutAborted, FString& OutError);
	METAHUMANMOCAP_API void CancelProcessPerformanceAsync();
	METAHUMANMOCAP_API UAnimSequence* ExportProcessedPerformance(
		const FString& PerformancePath,
		const FString& OutFolder,
		const FString& BaseName,
		bool bFaceTracking,
		FString& OutMeshPath,
		FString& OutAnimPath,
		FString& OutError);

	METAHUMANMOCAP_API void GetProcessingProgress(int32& OutCurrentFrame, int32& OutTotalFrames);

	METAHUMANMOCAP_API const TArray<FString>& MarkerlessRequiredPlugins();

	METAHUMANMOCAP_API TArray<FAMAPMarkerlessPluginState> CheckMarkerlessPlugins();

	METAHUMANMOCAP_API FString CheckMarkerlessPluginsJson();

	METAHUMANMOCAP_API bool EnableMarkerlessPlugins(const TArray<FString>& PluginNames, bool& OutNeedsRestart, FString& OutError);

	METAHUMANMOCAP_API UAnimSequence* MarkerlessCaptureToFolder(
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
		FString& OutError);
}
