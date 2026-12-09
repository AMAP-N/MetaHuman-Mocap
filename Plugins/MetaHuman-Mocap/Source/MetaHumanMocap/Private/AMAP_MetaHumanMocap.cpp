// Copyright 派戸 2026 All Rights Reserved.
#include "AMAP_MetaHumanMocap.h"
#include "Runtime/Launch/Resources/Version.h"

#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/Package.h"
#include "EditorAssetLibrary.h"
#include "ObjectTools.h"   

#include "Interfaces/IPluginManager.h"
#include "Interfaces/IProjectManager.h"
#include "Serialization/JsonWriter.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Async/TaskGraphInterfaces.h"
#include "Containers/Ticker.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/UnrealMemory.h"
#include "RenderingThread.h"

#include <atomic>

#ifndef AMAP_WITH_METAHUMAN
#define AMAP_WITH_METAHUMAN 0
#endif

#if AMAP_WITH_METAHUMAN
#include "MetaHumanPerformance.h"
#include "MetaHumanPerformanceExportUtils.h"
#include "CaptureData.h"            
#include "ImgMediaSource.h"         
#include "Sound/SoundWave.h"
#include "AssetToolsModule.h"
#include "AssetImportTask.h"
#include "IAssetTools.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogAMAPMetaHumanMocap, Log, All);

namespace
{
	constexpr int32 GTotalBodyTrackerStages = 5;
	std::atomic<int32> GProcessingCurrentFrame{ 0 };
	std::atomic<int32> GProcessingTotalFrames{ 0 };
	std::atomic<int32> GProcessingCompletedStages{ 0 };
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	TWeakObjectPtr<UMetaHumanPerformance> GAsyncPerf;
	FDelegateHandle GAsyncFrameHandle;
	FDelegateHandle GAsyncFinishHandle;
	FDelegateHandle GAsyncStageHandle;
	std::atomic<bool> GAsyncFinished{ false };
	bool GAsyncAborted = false;
	bool GAsyncEnforcing = false;
	double GAsyncLastEnforceTime = 0.0;
	FString GAsyncAbortReason;
#endif
}

namespace AMAPMetaHumanMocap
{
	void GetProcessingProgress(int32& OutCurrentFrame, int32& OutTotalFrames)
	{
		const int32 PerStage = GProcessingTotalFrames.load();
		if (PerStage <= 0)
		{
			OutCurrentFrame = 0;
			OutTotalFrames = 0;
			return;
		}
		const int32 Completed = FMath::Clamp(GProcessingCompletedStages.load(), 0, GTotalBodyTrackerStages - 1);
		const int32 CurInStage = FMath::Clamp(GProcessingCurrentFrame.load(), 0, PerStage);
		OutCurrentFrame = Completed * PerStage + CurInStage;
		OutTotalFrames = GTotalBodyTrackerStages * PerStage;
	}
}

namespace
{
	template <typename T>
	T* CreateAssetObject(const FString& PackageName, const FString& AssetName)
	{
		UPackage* Package = CreatePackage(*PackageName);
		if (!Package) { return nullptr; }
		Package->FullyLoad();

		T* Obj = NewObject<T>(Package, *AssetName, RF_Public | RF_Standalone);
		if (Obj)
		{
			FAssetRegistryModule::AssetCreated(Obj);
			Package->MarkPackageDirty();
			
			
			
			ThumbnailTools::CacheEmptyThumbnail(Obj->GetFullName(), Package);
		}
		return Obj;
	}
} 





const TArray<FString>& AMAPMetaHumanMocap::MarkerlessRequiredPlugins()
{
	
	
	static const TArray<FString> Plugins = {
		TEXT("MetaHumanBodyTracker"),   
		TEXT("MetaHuman"),              
		TEXT("MetaHumanCoreTech"),
		TEXT("NNERuntimeORT"),          
		TEXT("RigLogic"),
		TEXT("IKRig"),
		TEXT("CaptureData"),
		TEXT("CaptureManagerEditor"),
		TEXT("PerformanceCaptureCore"),
		TEXT("ImgMedia"),
	};
	return Plugins;
}

TArray<FAMAPMarkerlessPluginState> AMAPMetaHumanMocap::CheckMarkerlessPlugins()
{
	TArray<FAMAPMarkerlessPluginState> Out;
	IPluginManager& PM = IPluginManager::Get();
	for (const FString& Name : MarkerlessRequiredPlugins())
	{
		FAMAPMarkerlessPluginState S;
		S.Name = Name;
		if (TSharedPtr<IPlugin> P = PM.FindPlugin(Name))
		{
			S.bInstalled = true;
			S.bEnabled = P->IsEnabled();
			S.Friendly = P->GetFriendlyName();
		}
		if (S.Friendly.IsEmpty()) { S.Friendly = Name; }
		Out.Add(MoveTemp(S));
	}
	return Out;
}

FString AMAPMetaHumanMocap::CheckMarkerlessPluginsJson()
{
	FString Json;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Json);
	Writer->WriteArrayStart();
	for (const FAMAPMarkerlessPluginState& S : CheckMarkerlessPlugins())
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), S.Name);
		Writer->WriteValue(TEXT("friendly"), S.Friendly);
		Writer->WriteValue(TEXT("installed"), S.bInstalled);
		Writer->WriteValue(TEXT("enabled"), S.bEnabled);
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();
	Writer->Close();
	return Json;
}

bool AMAPMetaHumanMocap::EnableMarkerlessPlugins(
	const TArray<FString>& PluginNames, bool& OutNeedsRestart, FString& OutError)
{
	OutNeedsRestart = false;
	OutError.Reset();
#if WITH_EDITOR
	IProjectManager& ProjM = IProjectManager::Get();
	IPluginManager& PlugM = IPluginManager::Get();

	const TArray<FString>& Wanted = PluginNames.Num() > 0 ? PluginNames : MarkerlessRequiredPlugins();
	bool bAllOk = true;

	for (const FString& Name : Wanted)
	{
		TSharedPtr<IPlugin> P = PlugM.FindPlugin(Name);
		if (!P.IsValid())
		{
			OutError += FString::Printf(TEXT("%s は未インストールです。 "), *Name);
			bAllOk = false;
			continue;
		}
		if (P->IsEnabled())
		{
			continue;
		}
		FText FailReason;
		if (ProjM.SetPluginEnabled(Name, true, FailReason))
		{
			OutNeedsRestart = true;
		}
		else
		{
			OutError += FString::Printf(TEXT("%s: %s "), *Name, *FailReason.ToString());
			bAllOk = false;
		}
	}

	if (OutNeedsRestart)
	{
		FText SaveFail;
		if (!ProjM.SaveCurrentProjectToDisk(SaveFail))
		{
			OutError += FString::Printf(TEXT(".uproject の保存に失敗: %s"), *SaveFail.ToString());
			return false;
		}
	}
	return bAllOk;
#else
	OutError = TEXT("editor only");
	return false;
#endif
}

#if WITH_EDITOR && AMAP_WITH_METAHUMAN
namespace
{
	USoundWave* AMAP_ImportWav(const FString& WavPath, const FString& DestFolder, const FString& AssetName)
	{
		if (WavPath.IsEmpty() || !FPaths::FileExists(WavPath))
		{
			return nullptr;
		}
		UAssetImportTask* Task = NewObject<UAssetImportTask>();
		Task->Filename = WavPath;
		Task->DestinationPath = DestFolder;
		Task->DestinationName = AssetName;
		Task->bAutomated = true;
		Task->bSave = true;
		Task->bReplaceExisting = true;
		Task->bReplaceExistingSettings = false;

		FAssetToolsModule& ATM = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
		ATM.Get().ImportAssetTasks({ Task });

		for (UObject* Obj : Task->GetObjects())
		{
			if (USoundWave* Wav = Cast<USoundWave>(Obj))
			{
				UEditorAssetLibrary::SaveLoadedAsset(Wav, false);
				return Wav;
			}
		}
		return nullptr;
	}
}
#endif

#if WITH_EDITOR && AMAP_WITH_METAHUMAN
namespace
{
	FString AMAP_MakeWorkFolder(const FString& Folder, const FString& Stem)
	{
		FString WorkFolder = Folder / Stem;
		if (!UEditorAssetLibrary::DoesDirectoryExist(WorkFolder))
		{
			return WorkFolder;
		}
		for (int32 N = 1; N <= 999; ++N)
		{
			const FString Candidate = FString::Printf(TEXT("%s/%s_%03d"), *Folder, *Stem, N);
			if (!UEditorAssetLibrary::DoesDirectoryExist(Candidate))
			{
				return Candidate;
			}
		}
		return FString::Printf(TEXT("%s/%s_%s"), *Folder, *Stem,
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(6));
	}

	bool AMAP_CopyFrameSequence(
		const FString& ImageSequenceDir,
		const FString& Stem,
		FString& OutTokenizedPath,
		int32& OutFrameCount,
		FString& OutError,
		bool bUseFrameSequenceDirectly)
	{
		OutTokenizedPath.Reset();
		OutFrameCount = 0;
		if (ImageSequenceDir.IsEmpty() || !FPaths::DirectoryExists(ImageSequenceDir))
		{
			OutError = FString::Printf(TEXT("画像シーケンスのフォルダが見つかりません: %s"), *ImageSequenceDir);
			return false;
		}
		const FString RunTag = FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(8);
		const FString LocalFramesAbs = bUseFrameSequenceDirectly
			? FPaths::ConvertRelativePathToFull(ImageSequenceDir)
			: FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AMAP_MHMC") / (Stem + TEXT("_") + RunTag) / TEXT("frames"));
		IFileManager& FM = IFileManager::Get();
		FM.MakeDirectory(*LocalFramesAbs, true);
		TArray<FString> Pngs;
		FM.FindFiles(Pngs, *(ImageSequenceDir / TEXT("*.png")), true, false);
		Pngs.Sort();
		for (const FString& Name : Pngs)
		{
			if (!bUseFrameSequenceDirectly && FM.Copy(*(LocalFramesAbs / Name), *(ImageSequenceDir / Name), true, true) != COPY_OK)
			{
				OutError = TEXT("画像シーケンスのコピーに失敗しました。");
				return false;
			}
		}
		OutFrameCount = Pngs.Num();
		if (OutFrameCount == 0)
		{
			OutError = FString::Printf(TEXT("画像シーケンスに .png がありません: %s"), *ImageSequenceDir);
			return false;
		}
		const FString ProjectDirFull = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		OutTokenizedPath = LocalFramesAbs;
		if (FPaths::MakePathRelativeTo(OutTokenizedPath, *ProjectDirFull))
		{
			OutTokenizedPath = TEXT("{project_dir}/") + OutTokenizedPath;
		}
		return true;
	}

	USkeletalMesh* AMAP_FindFallbackMannyMesh()
	{
		FAssetRegistryModule& ARM = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> Assets;
		ARM.Get().GetAssetsByClass(USkeletalMesh::StaticClass()->GetClassPathName(), Assets, true);
		const TArray<FName> ExactNames = { FName(TEXT("SKM_Manny")), FName(TEXT("SK_Mannequin")) };
		for (const FName& Wanted : ExactNames)
		{
			for (const FAssetData& Asset : Assets)
			{
				if (Asset.AssetName == Wanted)
				{
					return Cast<USkeletalMesh>(Asset.GetAsset());
				}
			}
		}
		for (const FAssetData& Asset : Assets)
		{
			const FString Name = Asset.AssetName.ToString();
			if (Name.Contains(TEXT("Manny"), ESearchCase::IgnoreCase)
				|| Name.Contains(TEXT("Mannequin"), ESearchCase::IgnoreCase))
			{
				return Cast<USkeletalMesh>(Asset.GetAsset());
			}
		}
		return nullptr;
	}

	USkeletalMesh* AMAP_FindAutoPreviewMesh(const FString& SearchFolder)
	{
		FAssetRegistryModule& ARM = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> Assets;
		ARM.Get().GetAssetsByClass(USkeletalMesh::StaticClass()->GetClassPathName(), Assets, true);
		TArray<FString> Tokens = { TEXT("Preview"), TEXT("Converted"), TEXT("Auto"), TEXT("SMPL") };
		USkeletalMesh* FirstMesh = nullptr;
		for (const FString& Token : Tokens)
		{
			for (const FAssetData& Asset : Assets)
			{
				if (!SearchFolder.IsEmpty() && !Asset.PackageName.ToString().StartsWith(SearchFolder))
				{
					continue;
				}
				if (!FirstMesh)
				{
					FirstMesh = Cast<USkeletalMesh>(Asset.GetAsset());
				}
				if (Asset.AssetName.ToString().Contains(Token, ESearchCase::IgnoreCase))
				{
					return Cast<USkeletalMesh>(Asset.GetAsset());
				}
			}
		}
		return FirstMesh;
	}

	UObject* AMAP_ResolvePreviewObject(const FString& PreviewObjectPath, const FString& AutoSearchFolder, FString& OutResolvedPath, FString& OutError)
	{
		OutResolvedPath.Reset();
		OutError.Reset();
		if (PreviewObjectPath.IsEmpty() || PreviewObjectPath.Equals(TEXT("Auto"), ESearchCase::IgnoreCase))
		{
			if (USkeletalMesh* Converted = AMAP_FindAutoPreviewMesh(AutoSearchFolder))
			{
				OutResolvedPath = Converted->GetPathName();
				return Converted;
			}
			if (USkeletalMesh* Manny = AMAP_FindFallbackMannyMesh())
			{
				OutResolvedPath = Manny->GetPathName();
				return Manny;
			}
			return nullptr;
		}
		if (PreviewObjectPath.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			return nullptr;
		}
		UObject* Object = UEditorAssetLibrary::LoadAsset(PreviewObjectPath);
		if (!Object)
		{
			OutError = FString::Printf(TEXT("Preview Meshを読み込めません: %s"), *PreviewObjectPath);
			return nullptr;
		}
		OutResolvedPath = Object->GetPathName();
		return Object;
	}

	bool AMAP_CreateMediaAssets(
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
		bool bUseFrameSequenceDirectly = false)
	{
		OutCaptureDataPath.Reset();
		OutImageSourcePath.Reset();
		OutSoundWavePath.Reset();
		OutError.Reset();
		if (Fps <= 0.0)
		{
			OutError = TEXT("フレームレートが不正です。");
			return false;
		}
		const FString Folder = OutFolder.IsEmpty() ? TEXT("/Game/AMAP/MHMC") : OutFolder;
		const FString Stem = BaseName.IsEmpty() ? TEXT("Capture") : BaseName;
		const FString WorkFolder = AMAP_MakeWorkFolder(Folder, Stem);
		FString TokenFramesPath;
		int32 CopiedFrames = 0;
		if (!AMAP_CopyFrameSequence(ImageSequenceDir, Stem, TokenFramesPath, CopiedFrames, OutError, bUseFrameSequenceDirectly))
		{
			return false;
		}
		if (NumFrames <= 0)
		{
			NumFrames = CopiedFrames;
		}
		UImgMediaSource* Img = CreateAssetObject<UImgMediaSource>(WorkFolder / (Stem + TEXT("_Frames")), Stem + TEXT("_Frames"));
		if (!Img)
		{
			OutError = TEXT("ImgMediaSource アセットを作成できませんでした。");
			return false;
		}
		Img->SetTokenizedSequencePath(TokenFramesPath);
		Img->FrameRateOverride = FMath::IsNearlyEqual(Fps, FMath::RoundToDouble(Fps))
			? FFrameRate(FMath::RoundToInt(Fps), 1)
			: FFrameRate(FMath::RoundToInt(Fps * 1000.0), 1000);
		UEditorAssetLibrary::SaveLoadedAsset(Img, false);
		USoundWave* Wav = AMAP_ImportWav(WavPath, WorkFolder, Stem + TEXT("_Audio"));
		if (!WavPath.IsEmpty() && !Wav)
		{
			OutError = TEXT("抽出した音声をSoundWaveへ取り込めません。");
			return false;
		}
		UFootageCaptureData* CaptureData = CreateAssetObject<UFootageCaptureData>(
			WorkFolder / (Stem + TEXT("_CaptureData")), Stem + TEXT("_CaptureData"));
		if (!CaptureData)
		{
			OutError = TEXT("FootageCaptureData アセットを作成できませんでした。");
			return false;
		}
		CaptureData->ImageSequences.Reset();
		CaptureData->ImageSequences.Add(Img);
		CaptureData->AudioTracks.Reset();
		if (Wav) { CaptureData->AudioTracks.Add(Wav); }
		CaptureData->Metadata.FrameRate = Fps;
		CaptureData->Metadata.DeviceClass = EFootageDeviceClass::Unspecified;
		UEditorAssetLibrary::SaveLoadedAsset(CaptureData, false);
		OutCaptureDataPath = CaptureData->GetPathName();
		OutImageSourcePath = Img->GetPathName();
		OutSoundWavePath = Wav ? Wav->GetPathName() : FString();
		return true;
	}
}
#endif

bool AMAPMetaHumanMocap::IngestMediaToFolder(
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
	bool bUseFrameSequenceDirectly)
{
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	return AMAP_CreateMediaAssets(ImageSequenceDir, WavPath, Fps, NumFrames, OutFolder, BaseName,
		OutCaptureDataPath, OutImageSourcePath, OutSoundWavePath, OutError, bUseFrameSequenceDirectly);
#else
	OutError = TEXT("この環境では MetaHuman プラグインが利用できません。");
	return false;
#endif
}

bool AMAPMetaHumanMocap::PreparePerformance(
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
	FString& OutError)
{
	OutPerformancePath.Reset();
	OutPreviewObjectPath.Reset();
	OutError.Reset();
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	UFootageCaptureData* CaptureData = Cast<UFootageCaptureData>(UEditorAssetLibrary::LoadAsset(CaptureDataPath));
	if (!CaptureData)
	{
		OutError = TEXT("Capture Dataを読み込めません。");
		return false;
	}
	FString Stem = BaseName;
	if (Stem.IsEmpty())
	{
		Stem = CaptureData->GetName();
		Stem.RemoveFromEnd(TEXT("_CaptureData"));
	}
	const FString PerformanceFolder = OutFolder.IsEmpty()
		? FPackageName::GetLongPackagePath(CaptureData->GetOutermost()->GetName())
		: OutFolder / Stem;
	const FString PackagePath = PerformanceFolder / (Stem + TEXT("_Performance"));
	UMetaHumanPerformance* Perf = UEditorAssetLibrary::DoesAssetExist(PackagePath)
		? Cast<UMetaHumanPerformance>(UEditorAssetLibrary::LoadAsset(PackagePath))
		: nullptr;
	if (!Perf)
	{
		Perf = CreateAssetObject<UMetaHumanPerformance>(PackagePath, Stem + TEXT("_Performance"));
	}
	if (!Perf)
	{
		OutError = TEXT("MetaHumanPerformance アセットを作成できませんでした。");
		return false;
	}
	Perf->SetInputType(EDataInputType::MonoFootage);
	Perf->SetFootageCaptureData(CaptureData);
	Perf->SetBodyTracking(true);
	Perf->bFaceTracking = bFaceTracking;
	Perf->bEnableFootLocking = bFootLocking;
	Perf->bAutoBodyHeight = bAutoBodyHeight;
	if (!bAutoBodyHeight && BodyHeightCm > 0.f)
	{
		Perf->BodyHeight = BodyHeightCm;
	}
	if (NumFrames > 0)
	{
		Perf->SetProcessingRange(0, NumFrames);
	}
	UObject* PreviewObject = AMAP_ResolvePreviewObject(PreviewObjectPath, PerformanceFolder, OutPreviewObjectPath, OutError);
	if (!OutError.IsEmpty())
	{
		return false;
	}
	Perf->VisualizationObject = PreviewObject;
	Perf->Modify();
	Perf->PostEditChange();
	UEditorAssetLibrary::SaveLoadedAsset(Perf, false);
	OutPerformancePath = Perf->GetPathName();
	return true;
#else
	OutError = TEXT("この環境では MetaHuman プラグインが利用できません。");
	return false;
#endif
}

UAnimSequence* AMAPMetaHumanMocap::ProcessPerformance(
	const FString& PerformancePath,
	const FString& OutFolder,
	const FString& BaseName,
	bool bFaceTracking,
	FString& OutMeshPath,
	FString& OutAnimPath,
	FString& OutError)
{
	OutMeshPath.Reset();
	OutAnimPath.Reset();
	OutError.Reset();
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	UMetaHumanPerformance* Perf = Cast<UMetaHumanPerformance>(UEditorAssetLibrary::LoadAsset(PerformancePath));
	if (!Perf)
	{
		OutError = TEXT("MetaHumanPerformanceを読み込めません。");
		return nullptr;
	}
	FAMAPHardwareInfo HwInfo;
	QueryHardwareInfo(HwInfo);
	if (HwInfo.TotalCommitMB > 0 && (HwInfo.TotalCommitMB - HwInfo.UsedCommitMB) < 1536)
	{
		OutError = FString::Printf(TEXT("解析前の仮想メモリ(ページングファイル)残量が不足しています (%d / %d MB)。"), HwInfo.UsedCommitMB, HwInfo.TotalCommitMB);
		return nullptr;
	}
	const TRange<FFrameNumber> LimitRange = Perf->GetProcessingLimitFrameRange();
	GProcessingTotalFrames.store(LimitRange.GetUpperBoundValue().Value - LimitRange.GetLowerBoundValue().Value);
	GProcessingCurrentFrame.store(0);
	GProcessingCompletedStages.store(0);
	std::atomic<bool> bPipelineFinished{ false };
	FString AbortReason;
	bool bAbortedByGuard = false;
	BeginResourceEnforcement();
	ON_SCOPE_EXIT { EndResourceEnforcement(); };
	FDelegateHandle FrameHandle = Perf->OnFrameProcessed().AddLambda([](int32 InFrame)
	{
		GProcessingCurrentFrame.store(InFrame);
	});
	FDelegateHandle FinishHandle = Perf->OnProcessingFinished().AddLambda([&bPipelineFinished](TSharedPtr<const UE::MetaHuman::Pipeline::FPipelineData>)
	{
		bPipelineFinished.store(true);
	});
	FDelegateHandle StageHandle = Perf->OnStageProcessingFinished().AddLambda([](int32)
	{
		GProcessingCompletedStages.fetch_add(1);
		GProcessingCurrentFrame.store(0);
		FlushRenderingCommands();
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		FMemory::Trim(true);
		RefreshResourceEnforcement();
	});

	Perf->SetBlockingProcessing(false);
	const EStartPipelineErrorType PipeErr = Perf->StartPipeline(true);
	if (PipeErr != EStartPipelineErrorType::None)
	{
		Perf->OnFrameProcessed().Remove(FrameHandle);
		Perf->OnProcessingFinished().Remove(FinishHandle);
		Perf->OnStageProcessingFinished().Remove(StageHandle);
		GProcessingTotalFrames.store(0);
		GProcessingCompletedStages.store(0);
		OutError = FString::Printf(TEXT("MetaHuman パイプラインを開始できませんでした (%s)。"),
			PipeErr == EStartPipelineErrorType::NoFrames ? TEXT("処理フレームがありません")
			: PipeErr == EStartPipelineErrorType::Disabled ? TEXT("無効化されています") : TEXT("不明なエラー"));
		return nullptr;
	}

	double LastCheckTime = FPlatformTime::Seconds();
	double LastEnforceTime = LastCheckTime;
	while (!bPipelineFinished.load() && Perf->IsProcessing())
	{
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FTSTicker::GetCoreTicker().Tick(0.016f);
		FPlatformProcess::Sleep(0.016f);

		const double Now = FPlatformTime::Seconds();
		if ((Now - LastEnforceTime) >= 0.5)
		{
			LastEnforceTime = Now;
			RefreshResourceEnforcement();
		}
		if (!bAbortedByGuard && (Now - LastCheckTime) >= 0.25)
		{
			LastCheckTime = Now;
			FAMAPHardwareInfo LiveInfo;
			QueryHardwareInfo(LiveInfo);
			const int32 AvailCommit = LiveInfo.TotalCommitMB > LiveInfo.UsedCommitMB ? (LiveInfo.TotalCommitMB - LiveInfo.UsedCommitMB) : 0;
			if (LiveInfo.TotalCommitMB > 0 && AvailCommit < 1024)
			{
				AbortReason = FString::Printf(TEXT("解析を続けるためのコミットメモリが不足しています（残り %d MB）。"), AvailCommit);
				bAbortedByGuard = true;
				Perf->CancelPipeline();
			}
		}
	}
	FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
	Perf->OnFrameProcessed().Remove(FrameHandle);
	Perf->OnProcessingFinished().Remove(FinishHandle);
	Perf->OnStageProcessingFinished().Remove(StageHandle);
	GProcessingTotalFrames.store(0);
	GProcessingCompletedStages.store(0);
	if (bAbortedByGuard)
	{
		OutError = AbortReason;
		return nullptr;
	}
	UEditorAssetLibrary::SaveLoadedAsset(Perf, false);
	if (!UMetaHumanPerformanceExportUtils::CanExportBodyAnimation(Perf))
	{
		OutError = TEXT("処理は完了しましたが、書き出せるボディアニメーションがありません。");
		return nullptr;
	}
	UMetaHumanPerformanceExportAnimationSettings* Settings = NewObject<UMetaHumanPerformanceExportAnimationSettings>();
	Settings->bShowExportDialog = false;
	Settings->bAutoSaveAnimSequence = true;
	Settings->bExportBody = true;
	Settings->bExportFace = bFaceTracking;
	Settings->bEnableHeadMovement = false;
	Settings->bRemoveRedundantCurveKeys = true;
	Settings->ExportRange = EPerformanceExportRange::ProcessingRange;
#if ENGINE_MAJOR_VERSION > 5 || ENGINE_MINOR_VERSION >= 9
	Settings->ExportSkeleton = EPerformanceExportSkeleton::PerformerSkeleton;
	Settings->SourceSkeletalMesh = nullptr;
#else
	Settings->ExportSkeleton = EPerformanceExportSkeleton::Raw;
	Settings->SourceSkeletalMesh = nullptr;
	Settings->SMPLSourceSkeletalMesh = nullptr;
#endif
	const FString PerfFolder = FPackageName::GetLongPackagePath(Perf->GetOutermost()->GetName());
	FString Stem = BaseName;
	if (Stem.IsEmpty())
	{
		Stem = Perf->GetName();
		Stem.RemoveFromEnd(TEXT("_Performance"));
	}
	Settings->PackagePath = OutFolder.IsEmpty() ? PerfFolder : OutFolder;
	Settings->AssetName = Stem + TEXT("_SMPL");
	UAnimSequence* Out = UMetaHumanPerformanceExportUtils::ExportAnimationSequence(Perf, Settings);
	if (!Out)
	{
		OutError = TEXT("SMPLボディアニメーションの書き出しに失敗しました。");
		return nullptr;
	}
	USkeletalMesh* SmplMesh = Out->GetPreviewMesh();
	if (!SmplMesh)
	{
		OutError = TEXT("出力されたAnimSequenceのPreview Meshを取得できません。");
		return nullptr;
	}
	OutMeshPath = SmplMesh->GetPathName();
	OutAnimPath = Out->GetPathName();
	UEditorAssetLibrary::SaveLoadedAsset(Out, false);
	UEditorAssetLibrary::SaveLoadedAsset(SmplMesh, false);
	FMemory::Trim(true);
	return Out;
#else
	OutError = TEXT("この環境では MetaHuman プラグインが利用できません。");
	return nullptr;
#endif
}

bool AMAPMetaHumanMocap::StartProcessPerformanceAsync(const FString& PerformancePath, FString& OutError)
{
	OutError.Reset();
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	UMetaHumanPerformance* Perf = Cast<UMetaHumanPerformance>(UEditorAssetLibrary::LoadAsset(PerformancePath));
	if (!Perf)
	{
		OutError = TEXT("MetaHumanPerformanceを読み込めません。");
		return false;
	}
	FAMAPHardwareInfo HwInfo;
	QueryHardwareInfo(HwInfo);
	if (HwInfo.TotalCommitMB > 0 && (HwInfo.TotalCommitMB - HwInfo.UsedCommitMB) < 1536)
	{
		OutError = FString::Printf(TEXT("解析前の仮想メモリ(ページングファイル)残量が不足しています (%d / %d MB)。"), HwInfo.UsedCommitMB, HwInfo.TotalCommitMB);
		return false;
	}
	if (GAsyncPerf.IsValid())
	{
		GAsyncPerf->OnFrameProcessed().Remove(GAsyncFrameHandle);
		GAsyncPerf->OnProcessingFinished().Remove(GAsyncFinishHandle);
		GAsyncPerf->OnStageProcessingFinished().Remove(GAsyncStageHandle);
	}
	if (GAsyncEnforcing)
	{
		EndResourceEnforcement();
		GAsyncEnforcing = false;
	}
	GAsyncPerf = Perf;
	GAsyncFinished.store(false);
	GAsyncAborted = false;
	GAsyncAbortReason.Reset();
	const TRange<FFrameNumber> LimitRange = Perf->GetProcessingLimitFrameRange();
	GProcessingTotalFrames.store(FMath::Max(1, LimitRange.GetUpperBoundValue().Value - LimitRange.GetLowerBoundValue().Value));
	GProcessingCurrentFrame.store(0);
	GProcessingCompletedStages.store(0);
	BeginResourceEnforcement();
	GAsyncEnforcing = true;
	GAsyncLastEnforceTime = FPlatformTime::Seconds();
	GAsyncFrameHandle = Perf->OnFrameProcessed().AddLambda([](int32 InFrame)
	{
		GProcessingCurrentFrame.store(InFrame);
	});
	GAsyncFinishHandle = Perf->OnProcessingFinished().AddLambda([](TSharedPtr<const UE::MetaHuman::Pipeline::FPipelineData>)
	{
		GAsyncFinished.store(true);
		GProcessingCompletedStages.store(0);
		GProcessingTotalFrames.store(0);
		if (GAsyncEnforcing)
		{
			EndResourceEnforcement();
			GAsyncEnforcing = false;
		}
	});
	GAsyncStageHandle = Perf->OnStageProcessingFinished().AddLambda([](int32)
	{
		GProcessingCompletedStages.fetch_add(1);
		GProcessingCurrentFrame.store(0);
		FlushRenderingCommands();
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		FMemory::Trim(true);
		RefreshResourceEnforcement();
	});
	Perf->SetBlockingProcessing(false);
	const EStartPipelineErrorType PipeErr = Perf->StartPipeline(true);
	if (PipeErr != EStartPipelineErrorType::None)
	{
		Perf->OnFrameProcessed().Remove(GAsyncFrameHandle);
		Perf->OnProcessingFinished().Remove(GAsyncFinishHandle);
		Perf->OnStageProcessingFinished().Remove(GAsyncStageHandle);
		GAsyncPerf.Reset();
		GProcessingTotalFrames.store(0);
		GProcessingCompletedStages.store(0);
		if (GAsyncEnforcing)
		{
			EndResourceEnforcement();
			GAsyncEnforcing = false;
		}
		OutError = FString::Printf(TEXT("MetaHuman パイプラインを開始できませんでした (%s)。"),
			PipeErr == EStartPipelineErrorType::NoFrames ? TEXT("処理フレームがありません")
			: PipeErr == EStartPipelineErrorType::Disabled ? TEXT("無効化されています") : TEXT("不明なエラー"));
		return false;
	}
	return true;
#else
	OutError = TEXT("この環境では MetaHuman プラグインが利用できません。");
	return false;
#endif
}

bool AMAPMetaHumanMocap::PollProcessPerformanceAsync(bool& OutFinished, bool& OutAborted, FString& OutError)
{
	OutFinished = false;
	OutAborted = false;
	OutError.Reset();
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	if (!GAsyncPerf.IsValid())
	{
		GProcessingTotalFrames.store(0);
		GProcessingCompletedStages.store(0);
		if (GAsyncEnforcing)
		{
			EndResourceEnforcement();
			GAsyncEnforcing = false;
		}
		OutFinished = true;
		OutAborted = GAsyncAborted;
		OutError = GAsyncAbortReason;
		return false;
	}
	UMetaHumanPerformance* Perf = GAsyncPerf.Get();
	if (!GAsyncFinished.load() && Perf->IsProcessing())
	{
		const double Now = FPlatformTime::Seconds();
		if ((Now - GAsyncLastEnforceTime) >= 0.5)
		{
			GAsyncLastEnforceTime = Now;
			RefreshResourceEnforcement();
		}
		if (!GAsyncAborted)
		{
			FAMAPHardwareInfo LiveInfo;
			QueryHardwareInfo(LiveInfo);
			const int32 AvailCommit = LiveInfo.TotalCommitMB > LiveInfo.UsedCommitMB ? (LiveInfo.TotalCommitMB - LiveInfo.UsedCommitMB) : 0;
			if (LiveInfo.TotalCommitMB > 0 && AvailCommit < 1024)
			{
				GAsyncAbortReason = FString::Printf(TEXT("解析を続けるためのコミットメモリが不足しています（残り %d MB）。"), AvailCommit);
				GAsyncAborted = true;
				Perf->CancelPipeline();
			}
		}
		return true;
	}
	Perf->OnFrameProcessed().Remove(GAsyncFrameHandle);
	Perf->OnProcessingFinished().Remove(GAsyncFinishHandle);
	Perf->OnStageProcessingFinished().Remove(GAsyncStageHandle);
	GAsyncPerf.Reset();
	GProcessingTotalFrames.store(0);
	GProcessingCompletedStages.store(0);
	if (GAsyncEnforcing)
	{
		EndResourceEnforcement();
		GAsyncEnforcing = false;
	}
	OutFinished = true;
	OutAborted = GAsyncAborted;
	OutError = GAsyncAbortReason;
	return true;
#else
	OutFinished = true;
	return false;
#endif
}

void AMAPMetaHumanMocap::CancelProcessPerformanceAsync()
{
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	if (GAsyncPerf.IsValid())
	{
		GAsyncAborted = true;
		if (GAsyncAbortReason.IsEmpty())
		{
			GAsyncAbortReason = TEXT("ユーザーにより中止されました。");
		}
		GAsyncPerf->CancelPipeline();
	}
	else if (GAsyncEnforcing)
	{
		EndResourceEnforcement();
		GAsyncEnforcing = false;
	}
#endif
}

UAnimSequence* AMAPMetaHumanMocap::ExportProcessedPerformance(
	const FString& PerformancePath,
	const FString& OutFolder,
	const FString& BaseName,
	bool bFaceTracking,
	FString& OutMeshPath,
	FString& OutAnimPath,
	FString& OutError)
{
	OutMeshPath.Reset();
	OutAnimPath.Reset();
	OutError.Reset();
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	UMetaHumanPerformance* Perf = Cast<UMetaHumanPerformance>(UEditorAssetLibrary::LoadAsset(PerformancePath));
	if (!Perf)
	{
		OutError = TEXT("MetaHumanPerformanceを読み込めません。");
		return nullptr;
	}
	UEditorAssetLibrary::SaveLoadedAsset(Perf, false);
	if (!UMetaHumanPerformanceExportUtils::CanExportBodyAnimation(Perf))
	{
		OutError = TEXT("処理は完了しましたが、書き出せるボディアニメーションがありません。");
		return nullptr;
	}
	UMetaHumanPerformanceExportAnimationSettings* Settings = NewObject<UMetaHumanPerformanceExportAnimationSettings>();
	Settings->bShowExportDialog = false;
	Settings->bAutoSaveAnimSequence = true;
	Settings->bExportBody = true;
	Settings->bExportFace = bFaceTracking;
	Settings->bEnableHeadMovement = false;
	Settings->bRemoveRedundantCurveKeys = true;
	Settings->ExportRange = EPerformanceExportRange::ProcessingRange;
#if ENGINE_MAJOR_VERSION > 5 || ENGINE_MINOR_VERSION >= 9
	Settings->ExportSkeleton = EPerformanceExportSkeleton::PerformerSkeleton;
	Settings->SourceSkeletalMesh = nullptr;
#else
	Settings->ExportSkeleton = EPerformanceExportSkeleton::Raw;
	Settings->SourceSkeletalMesh = nullptr;
	Settings->SMPLSourceSkeletalMesh = nullptr;
#endif
	const FString PerfFolder = FPackageName::GetLongPackagePath(Perf->GetOutermost()->GetName());
	FString Stem = BaseName;
	if (Stem.IsEmpty())
	{
		Stem = Perf->GetName();
		Stem.RemoveFromEnd(TEXT("_Performance"));
	}
	Settings->PackagePath = OutFolder.IsEmpty() ? PerfFolder : OutFolder;
	Settings->AssetName = Stem + TEXT("_SMPL");
	UAnimSequence* Out = UMetaHumanPerformanceExportUtils::ExportAnimationSequence(Perf, Settings);
	if (!Out)
	{
		OutError = TEXT("SMPLボディアニメーションの書き出しに失敗しました。");
		return nullptr;
	}
	USkeletalMesh* SmplMesh = Out->GetPreviewMesh();
	if (!SmplMesh)
	{
		OutError = TEXT("出力されたAnimSequenceのPreview Meshを取得できません。");
		return nullptr;
	}
	OutMeshPath = SmplMesh->GetPathName();
	OutAnimPath = Out->GetPathName();
	UEditorAssetLibrary::SaveLoadedAsset(Out, false);
	UEditorAssetLibrary::SaveLoadedAsset(SmplMesh, false);
	FMemory::Trim(true);
	return Out;
#else
	OutError = TEXT("この環境では MetaHuman プラグインが利用できません。");
	return nullptr;
#endif
}

UAnimSequence* AMAPMetaHumanMocap::MarkerlessCaptureToFolder(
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
	FString& OutError)
{
	OutError.Reset();
	OutPerformancePath.Reset();
	OutMeshPath.Reset();
#if WITH_EDITOR && AMAP_WITH_METAHUMAN
	if (ImageSequenceDir.IsEmpty() || !FPaths::DirectoryExists(ImageSequenceDir))
	{
		OutError = FString::Printf(TEXT("画像シーケンスのフォルダが見つかりません: %s"), *ImageSequenceDir);
		return nullptr;
	}
	if (Fps <= 0.0)
	{
		OutError = TEXT("フレームレートが不正です。");
		return nullptr;
	}

	const FString Folder = OutFolder.IsEmpty() ? TEXT("/Game/AMAP/MHMC") : OutFolder;
	const FString Stem = BaseName.IsEmpty() ? TEXT("Capture") : BaseName;

	
	FString WorkFolder = Folder / Stem;
	if (UEditorAssetLibrary::DoesDirectoryExist(WorkFolder))
	{
		WorkFolder.Empty();
		for (int32 N = 1; N <= 999; ++N)
		{
			const FString Candidate = FString::Printf(TEXT("%s/%s_%03d"), *Folder, *Stem, N);
			if (!UEditorAssetLibrary::DoesDirectoryExist(Candidate))
			{
				WorkFolder = Candidate;
				break;
			}
		}
		if (WorkFolder.IsEmpty())
		{
			WorkFolder = FString::Printf(TEXT("%s/%s_%s"), *Folder, *Stem,
				*FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(6));
		}
	}

	
	
	
	const FString RunTag = FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(8);
	const FString LocalFramesAbs = FPaths::ConvertRelativePathToFull(
		FPaths::ProjectSavedDir() / TEXT("AMAP_MHMC") / (Stem + TEXT("_") + RunTag) / TEXT("frames"));
	{
		IFileManager& FM = IFileManager::Get();
		FM.MakeDirectory(*LocalFramesAbs, true);
		TArray<FString> Pngs;
		FM.FindFiles(Pngs, *(ImageSequenceDir / TEXT("*.png")), true, false);
		Pngs.Sort();
		for (const FString& Name : Pngs)
		{
			FM.Copy(*(LocalFramesAbs / Name), *(ImageSequenceDir / Name), true, true);
		}
		UE_LOG(LogAMAPMetaHumanMocap, Display, TEXT("[MHMC] copied %d frame(s) -> %s"), Pngs.Num(), *LocalFramesAbs);
		if (Pngs.Num() == 0)
		{
			OutError = FString::Printf(TEXT("画像シーケンスに .png がありません: %s"), *ImageSequenceDir);
			return nullptr;
		}
		if (NumFrames <= 0) { NumFrames = Pngs.Num(); }
	}
	const FString ProjectDirFull = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	FString TokenFramesPath = LocalFramesAbs;
	if (FPaths::MakePathRelativeTo(TokenFramesPath, *ProjectDirFull))
	{
		TokenFramesPath = TEXT("{project_dir}/") + TokenFramesPath;
	}

	
	UImgMediaSource* Img = CreateAssetObject<UImgMediaSource>(
		WorkFolder / (Stem + TEXT("_Frames")), Stem + TEXT("_Frames"));
	if (!Img)
	{
		OutError = TEXT("ImgMediaSource アセットを作成できませんでした。");
		return nullptr;
	}
	Img->SetTokenizedSequencePath(TokenFramesPath);
	Img->FrameRateOverride = FMath::IsNearlyEqual(Fps, FMath::RoundToDouble(Fps))
		? FFrameRate(FMath::RoundToInt(Fps), 1)
		: FFrameRate(FMath::RoundToInt(Fps * 1000.0), 1000);
	UEditorAssetLibrary::SaveLoadedAsset(Img, false);
	UE_LOG(LogAMAPMetaHumanMocap, Display, TEXT("[MHMC] ImgMediaSource path='%s'  fullPath='%s'  dirExists=%d"),
		*Img->GetSequencePath(), *Img->GetFullPath(), FPaths::DirectoryExists(Img->GetFullPath()) ? 1 : 0);

	
	USoundWave* Wav = AMAP_ImportWav(WavPath, WorkFolder, Stem + TEXT("_Audio"));

	
	UFootageCaptureData* CaptureData = CreateAssetObject<UFootageCaptureData>(
		WorkFolder / (Stem + TEXT("_CaptureData")), Stem + TEXT("_CaptureData"));
	if (!CaptureData)
	{
		OutError = TEXT("FootageCaptureData アセットを作成できませんでした。");
		return nullptr;
	}
	CaptureData->ImageSequences.Reset();
	CaptureData->ImageSequences.Add(Img);
	CaptureData->AudioTracks.Reset();
	if (Wav) { CaptureData->AudioTracks.Add(Wav); }
	CaptureData->Metadata.FrameRate = Fps;
	CaptureData->Metadata.DeviceClass = EFootageDeviceClass::Unspecified;
	UEditorAssetLibrary::SaveLoadedAsset(CaptureData, false);

	
	UMetaHumanPerformance* Perf = CreateAssetObject<UMetaHumanPerformance>(
		WorkFolder / (Stem + TEXT("_Performance")), Stem + TEXT("_Performance"));
	if (!Perf)
	{
		OutError = TEXT("MetaHumanPerformance アセットを作成できませんでした。");
		return nullptr;
	}
	Perf->SetInputType(EDataInputType::MonoFootage);
	Perf->SetFootageCaptureData(CaptureData);
	if (Perf->FootageCaptureData == nullptr)
	{
		OutError = TEXT("FootageCaptureData が Performance に受け付けられませんでした（フレームレート不正の可能性）。");
		return nullptr;
	}
	Perf->SetBodyTracking(true);
	Perf->bFaceTracking = bFaceTracking;
	Perf->bEnableFootLocking = bFootLocking;
	Perf->bAutoBodyHeight = bAutoBodyHeight;
	if (!bAutoBodyHeight && BodyHeightCm > 0.f)
	{
		Perf->BodyHeight = BodyHeightCm;
	}
	Perf->SetProcessingRange(0, FMath::Max(1, NumFrames));

	{
		const TRange<FFrameNumber> Limit = Perf->GetProcessingLimitFrameRange();
		UE_LOG(LogAMAPMetaHumanMocap, Display,
			TEXT("[MHMC] processing range = [%d, %d)  limit = [%d, %d)  numFrames=%d"),
			Perf->StartFrameToProcess, Perf->EndFrameToProcess,
			Limit.GetLowerBoundValue().Value, Limit.GetUpperBoundValue().Value, NumFrames);
	}
	UEditorAssetLibrary::SaveLoadedAsset(Perf, false);

	Perf->SetBlockingProcessing(true);
	UE_LOG(LogAMAPMetaHumanMocap, Display, TEXT("[MHMC] Starting MetaHuman markerless pipeline for '%s' ..."), *Perf->GetName());
	const EStartPipelineErrorType PipeErr = Perf->StartPipeline( true);
	if (PipeErr != EStartPipelineErrorType::None)
	{
		OutError = FString::Printf(
			TEXT("MetaHuman パイプラインを開始できませんでした (%s)。"),
			PipeErr == EStartPipelineErrorType::NoFrames ? TEXT("処理フレームがありません")
			: PipeErr == EStartPipelineErrorType::Disabled ? TEXT("無効化されています")
			: TEXT("不明なエラー"));
		return nullptr;
	}
	
	
	
	
	
	UEditorAssetLibrary::SaveLoadedAsset(Perf, false);
	UE_LOG(LogAMAPMetaHumanMocap, Display,
		TEXT("[MHMC] Pipeline finished. processedFrames=%d  hasBodyData=%d  range=[%d,%d)"),
		Perf->GetNumberOfProcessedFrames(),
		UMetaHumanPerformanceExportUtils::CanExportBodyAnimation(Perf) ? 1 : 0,
		Perf->StartFrameToProcess, Perf->EndFrameToProcess);
	OutPerformancePath = Perf->GetPathName();

	
	
	
	
	
	
	if (!UMetaHumanPerformanceExportUtils::CanExportBodyAnimation(Perf))
	{
		OutError = TEXT("処理は完了しましたが、書き出せるボディアニメーションがありません。");
		return nullptr;
	}
	UMetaHumanPerformanceExportAnimationSettings* Settings =
		NewObject<UMetaHumanPerformanceExportAnimationSettings>();
	Settings->bShowExportDialog     = false;
	Settings->bAutoSaveAnimSequence = true;
	Settings->bExportBody           = true;
	Settings->bExportFace           = bFaceTracking;   
	Settings->bEnableHeadMovement   = false;
	Settings->bRemoveRedundantCurveKeys = true;
	Settings->ExportRange           = EPerformanceExportRange::ProcessingRange;
#if ENGINE_MAJOR_VERSION > 5 || ENGINE_MINOR_VERSION >= 9
	Settings->ExportSkeleton        = EPerformanceExportSkeleton::PerformerSkeleton;
	Settings->SourceSkeletalMesh    = nullptr;
#else
	Settings->ExportSkeleton        = EPerformanceExportSkeleton::Raw;
	Settings->SourceSkeletalMesh    = nullptr;
	Settings->SMPLSourceSkeletalMesh = nullptr;
#endif
	Settings->PackagePath           = WorkFolder;      
	Settings->AssetName             = Stem + TEXT("_SMPL");

	UAnimSequence* Out = UMetaHumanPerformanceExportUtils::ExportAnimationSequence(Perf, Settings);
	if (!Out)
	{
		OutError = TEXT("SMPL ボディアニメーションの書き出しに失敗しました（ExportAnimationSequence が null）。");
		return nullptr;
	}

	
	
	
	
	
	const FString MeshName = FString::Printf(TEXT("SKM_%s"), *Stem);
	const FString SkelName = FString::Printf(TEXT("SK_%s"),  *Stem);
	const FString AnimName = FString::Printf(TEXT("AnimSequence_%s"), *Stem);

	USkeletalMesh* SmplMesh = Cast<USkeletalMesh>(Settings->TargetSkeletonOrSkeletalMesh);
	if (!SmplMesh) { SmplMesh = Out->GetPreviewMesh(); }

	
	if (SmplMesh && SmplMesh->GetName() != MeshName)
	{
		const FString NewPath = WorkFolder / MeshName;
		if (UEditorAssetLibrary::RenameAsset(SmplMesh->GetPathName(), NewPath))
		{
			if (USkeletalMesh* M = Cast<USkeletalMesh>(UEditorAssetLibrary::LoadAsset(NewPath))) { SmplMesh = M; }
		}
	}

	
	USkeleton* OwnSkel = nullptr;
	if (SmplMesh)
	{
		if (USkeleton* SrcSkel = SmplMesh->GetSkeleton())
		{
			UPackage* SkelPkg = CreatePackage(*(WorkFolder / SkelName));
			SkelPkg->FullyLoad();
			OwnSkel = DuplicateObject<USkeleton>(SrcSkel, SkelPkg, *SkelName);
			OwnSkel->SetFlags(RF_Public | RF_Standalone);
			FAssetRegistryModule::AssetCreated(OwnSkel);
			SkelPkg->MarkPackageDirty();
			ThumbnailTools::CacheEmptyThumbnail(OwnSkel->GetFullName(), SkelPkg);

			SmplMesh->SetSkeleton(OwnSkel);
			SmplMesh->Modify();
			OwnSkel->SetPreviewMesh(SmplMesh);
			OwnSkel->MergeAllBonesToBoneTree(SmplMesh);
		}
	}

	
	if (OwnSkel)
	{
		Out->SetSkeleton(OwnSkel);
		Out->SetPreviewMesh(SmplMesh);
		Out->RetargetSource = NAME_None;
		Out->SetRetargetSourceAsset(SmplMesh);
		Out->PostEditChange();
	}
	if (Out->GetName() != AnimName)
	{
		const FString NewPath = WorkFolder / AnimName;
		if (UEditorAssetLibrary::RenameAsset(Out->GetPathName(), NewPath))
		{
			if (UAnimSequence* A = Cast<UAnimSequence>(UEditorAssetLibrary::LoadAsset(NewPath))) { Out = A; }
		}
	}

	
	
	
	for (UObject* A : TArray<UObject*>{ SmplMesh, OwnSkel, Out })
	{
		if (!A) { continue; }
		ThumbnailTools::CacheEmptyThumbnail(A->GetFullName(), A->GetOutermost());
		UEditorAssetLibrary::SaveLoadedAsset(A, false);
	}
	OutMeshPath = SmplMesh ? SmplMesh->GetPathName() : FString();

	
	

	UE_LOG(LogAMAPMetaHumanMocap, Display, TEXT("[MHMC] Wrote %s  (mesh: %s  Performance: %s)"),
		*Out->GetPathName(), *OutMeshPath, *OutPerformancePath);
	return Out;
#else
	OutError = TEXT("この環境では MetaHuman プラグインが利用できません。");
	return nullptr;
#endif
}
