#include "AMAP_MetaHumanMocap.h"
#include "MetaHumanMocapUI.h"

class FMetaHumanMocapModule final : public IAMAPMetaHumanMocapModule
{
public:
	virtual void StartupModule() override
	{
		MetaHumanMocapUI::RegisterMenu();
	}

	virtual void ShutdownModule() override
	{
		AMAPMetaHumanMocap::CancelVideoExtract();
		AMAPMetaHumanMocap::CancelProcessPerformanceAsync();
		AMAPMetaHumanMocap::EndResourceEnforcement();
		MetaHumanMocapUI::UnregisterMenu();
	}

	bool ProbeVideo(const FString& VideoPath, FAMAPVideoInfo& OutInfo, FString& OutError) override
	{
		return AMAPMetaHumanMocap::ProbeVideo(VideoPath, OutInfo, OutError);
	}

	bool IngestVideoToFolder(const FString& VideoPath, double Fps, const FString& OutFolder,
		const FString& BaseName, int32& OutNumFrames, FString& OutCaptureDataPath,
		FString& OutImageSourcePath, FString& OutSoundWavePath, FString& OutError) override
	{
		return AMAPMetaHumanMocap::IngestVideoToFolder(VideoPath, Fps, OutFolder, BaseName,
			OutNumFrames, OutCaptureDataPath, OutImageSourcePath, OutSoundWavePath, OutError);
	}

	bool IngestMediaToFolder(const FString& ImageSequenceDir, const FString& WavPath, double Fps,
		int32 NumFrames, const FString& OutFolder, const FString& BaseName,
		FString& OutCaptureDataPath, FString& OutImageSourcePath, FString& OutSoundWavePath,
		FString& OutError) override
	{
		return AMAPMetaHumanMocap::IngestMediaToFolder(ImageSequenceDir, WavPath, Fps, NumFrames,
			OutFolder, BaseName, OutCaptureDataPath, OutImageSourcePath, OutSoundWavePath, OutError);
	}

	bool PreparePerformance(const FString& CaptureDataPath, const FString& OutFolder,
		const FString& BaseName, int32 NumFrames, bool bFaceTracking, bool bFootLocking,
		bool bAutoBodyHeight, float BodyHeightCm, const FString& PreviewObjectPath,
		FString& OutPerformancePath, FString& OutPreviewObjectPath, FString& OutError) override
	{
		return AMAPMetaHumanMocap::PreparePerformance(CaptureDataPath, OutFolder, BaseName, NumFrames,
			bFaceTracking, bFootLocking, bAutoBodyHeight, BodyHeightCm, PreviewObjectPath,
			OutPerformancePath, OutPreviewObjectPath, OutError);
	}

	UAnimSequence* ProcessPerformance(const FString& PerformancePath, const FString& OutFolder,
		const FString& BaseName, bool bFaceTracking, FString& OutMeshPath, FString& OutAnimPath,
		FString& OutError) override
	{
		return AMAPMetaHumanMocap::ProcessPerformance(PerformancePath, OutFolder, BaseName,
			bFaceTracking, OutMeshPath, OutAnimPath, OutError);
	}

	void GetProcessingProgress(int32& OutCurrentFrame, int32& OutTotalFrames) const override
	{
		AMAPMetaHumanMocap::GetProcessingProgress(OutCurrentFrame, OutTotalFrames);
		if (OutTotalFrames == 0)
		{
			AMAPMetaHumanMocap::GetVideoIngestProgress(OutCurrentFrame, OutTotalFrames);
		}
	}

	UAnimSequence* MarkerlessCaptureToFolder(const FString& ImageSequenceDir, const FString& WavPath,
		double Fps, int32 NumFrames, const FString& OutFolder, const FString& BaseName,
		bool bFaceTracking, bool bFootLocking, bool bAutoBodyHeight, float BodyHeightCm,
		FString& OutPerformancePath, FString& OutMeshPath, FString& OutError) override
	{
		return AMAPMetaHumanMocap::MarkerlessCaptureToFolder(ImageSequenceDir, WavPath, Fps, NumFrames,
			OutFolder, BaseName, bFaceTracking, bFootLocking, bAutoBodyHeight, BodyHeightCm,
			OutPerformancePath, OutMeshPath, OutError);
	}
};

IMPLEMENT_MODULE(FMetaHumanMocapModule, MetaHumanMocap)
