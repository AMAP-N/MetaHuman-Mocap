// Copyright 派戸 2026 All Rights Reserved.
#include "AMAP_MetaHumanMocap.h"
#include "MP4Track.h"
#include "MP4DataReader.h"
#include "Utils/MPEG/ElectraUtilsMP4.h"
#include "Utils/MPEG/ElectraUtilsMPEGVideo.h"
#include "IElectraCodecFactoryModule.h"
#include "IElectraCodecFactory.h"
#include "IElectraDecoderOutputVideo.h"
#include "IElectraDecoderOutputAudio.h"
#include "IElectraDecoderFeaturesAndOptions.h"
#include "ElectraDecodersUtils.h"
#include "DSP/SampleRateConverter.h"
#include "Async/ParallelFor.h"
#include "Async/Async.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/UnrealMemory.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopeLock.h"
#include "RenderingThread.h"
#include <atomic>
THIRD_PARTY_INCLUDES_START
#include "png.h"
THIRD_PARTY_INCLUDES_END

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include <mfapi.h>
#include <mfobjects.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <psapi.h>
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	std::atomic<int32> GVideoCurrent{0};
	std::atomic<int32> GVideoTotal{0};
	std::atomic<bool> GVideoCancel{false};
	FCriticalSection GResourceLimitsLock;
	bool GResourceLimitsInitialized = false;
	FAMAPResourceLimits GResourceLimits;
	FCriticalSection GEnforceLock;
	int32 GEnforceRefCount = 0;
	int32 GSavedStreamingPoolMB = -1;
#if PLATFORM_WINDOWS
	DWORD_PTR GSavedAffinityMask = 0;
	bool bAffinityApplied = false;
	bool bWorkingSetApplied = false;
#endif

	struct FTrack
	{
		TSharedPtr<MP4Boxes::FMP4Track, ESPMode::ThreadSafe> Samples;
		Electra::FCodecTypeFormat Format;
	};

	struct FMovie
	{
		TSharedPtr<MP4Utilities::FMP4FileDataReader, ESPMode::ThreadSafe> Reader;
		TArray<TSharedPtr<MP4Boxes::FMP4BoxBase>> Boxes;
		FTrack Video;
		FTrack Audio;
		FAMAPVideoInfo Info;

		bool Open(const FString& Path, FString& Error)
		{
			const TCHAR* Modules[] = { TEXT("ElectraDecoders"), TEXT("AV1DecoderElectra"), TEXT("VPxDecoderElectra"), TEXT("OpusDecoderElectra"), TEXT("ElectraCodecFactory") };
			for (const TCHAR* Module : Modules)
			{
				if (!FModuleManager::Get().LoadModulePtr<IModuleInterface>(Module)) { Error = FString::Printf(TEXT("動画デコーダーをロードできません: %s"), Module); return false; }
			}
			Reader = MP4Utilities::FMP4FileDataReader::Create();
			if (!Reader->Open(Path)) { Error = Reader->GetLastError(); return false; }
			MP4Utilities::FMP4BoxLocator Locator;
			TArray<TSharedPtr<MP4Utilities::FMP4BoxData, ESPMode::ThreadSafe>> RawBoxes;
			if (!Locator.LocateAndReadRootBoxes(RawBoxes, Reader, {}, {}, false, {}, {}))
			{
				Error = TEXT("動画のコンテナを読み込めません。MP4/MOV形式を使用してください。 ") + Locator.GetLastError();
				return false;
			}
			TSharedPtr<MP4Boxes::FMP4BoxMOOV> Moov;
			for (const auto& Raw : RawBoxes)
			{
				MP4Boxes::FMP4BoxTreeParser Parser;
				if (!Parser.ParseBoxTree(Raw)) { Error = TEXT("動画のボックス構造が不正です。"); return false; }
				auto Box = Parser.GetBoxTree();
				Boxes.Add(Box);
				if (Box->GetType() == MP4Utilities::MakeBoxAtom('m','o','o','v')) Moov = StaticCastSharedPtr<MP4Boxes::FMP4BoxMOOV>(Box);
			}
			if (!Moov) { Error = TEXT("MP4/MOVのmoovボックスがありません。"); return false; }
			auto Mvhd = Moov->FindBoxRecursive<MP4Boxes::FMP4BoxMVHD>(MP4Utilities::MakeBoxAtom('m','v','h','d'));
			if (!Mvhd) { Error = TEXT("動画の時間情報がありません。"); return false; }
			auto Duration = Mvhd->GetDuration();
			auto Mvex = Moov->FindBoxRecursive<MP4Boxes::FMP4BoxMVEX>(MP4Utilities::MakeBoxAtom('m','v','e','x'));
			TArray<TSharedPtr<MP4Boxes::FMP4BoxTRAK, ESPMode::ThreadSafe>> Tracks;
			Moov->GetAllBoxInstances(Tracks, MP4Utilities::MakeBoxAtom('t','r','a','k'));
			for (const auto& Track : Tracks)
			{
				auto Tkhd = Track->FindBoxRecursive<MP4Boxes::FMP4BoxTKHD>(MP4Utilities::MakeBoxAtom('t','k','h','d'));
				if (!Tkhd || !Tkhd->IsEnabled()) continue;
				FTrack Candidate;
				Electra::FDRMTypeFormat DRM;
				Electra::FDecoderInformation DecoderInfo;
				FString Message;
				if (!ElectraDecodersUtil::MP4::GetTrackFormatInfo(Message, Candidate.Format, DRM, DecoderInfo, Track, Tkhd->GetTrackID(), true))
				{
					Error = Message; return false;
				}
				if (Candidate.Format.Type != Electra::FCodecTypeFormat::EType::Video && Candidate.Format.Type != Electra::FCodecTypeFormat::EType::Audio) continue;
				if (DRM.IsEncrypted() || !DecoderInfo.bIsDecodable) { Error = TEXT("未対応または暗号化されたコーデックです: ") + Candidate.Format.RFC6381; return false; }
				TSharedPtr<MP4Boxes::FMP4Track::FFragmentInfo, ESPMode::ThreadSafe> Fragment;
				if (Mvex)
				{
					Fragment = MakeShared<MP4Boxes::FMP4Track::FFragmentInfo, ESPMode::ThreadSafe>();
					if (!Fragment->Prepare(Track, Mvex, Boxes)) { Error = TEXT("動画フラグメントを読み込めません。"); return false; }
				}
				Candidate.Samples = MP4Boxes::FMP4Track::Create(Track, Fragment);
				if (!Candidate.Samples->Prepare(Duration, Duration)) { Error = Candidate.Samples->GetLastError(); return false; }
				if (Candidate.Format.Type == Electra::FCodecTypeFormat::EType::Video && !Video.Samples) Video = MoveTemp(Candidate);
				else if (Candidate.Format.Type == Electra::FCodecTypeFormat::EType::Audio && !Audio.Samples) Audio = MoveTemp(Candidate);
			}
			if (!Video.Samples || !Video.Format.Properties.IsType<Electra::FCodecTypeFormat::FVideo>()) { Error = TEXT("使用できる映像トラックがありません。"); return false; }
			const auto& V = Video.Format.Properties.Get<Electra::FCodecTypeFormat::FVideo>();
			Info.Width = V.Width;
			Info.Height = V.Height;
			Info.DurationSeconds = Video.Samples->GetMappedTrackDuration().GetAsTimespan().GetTotalSeconds();
			Info.Fps = V.FrameRate.IsValid() ? V.FrameRate.AsDecimal() : Video.Samples->GetNumberOfSamples() / Info.DurationSeconds;
			Info.Codec = Video.Format.RFC6381;
			Info.bHasAudio = Audio.Samples.IsValid();
			Info.AudioInfo = TEXT("なし");
			if (Info.bHasAudio)
			{
				const auto& A = Audio.Format.Properties.Get<Electra::FCodecTypeFormat::FAudio>();
				Info.AudioInfo = FString::Printf(TEXT("%s / %uch / %uHz"), *Audio.Format.RFC6381, A.NumChannels, A.SampleRate);
			}
			if (!FMath::IsFinite(Info.DurationSeconds) || Info.DurationSeconds <= 0.0 || Info.Width < 2 || Info.Height < 2)
			{
				Error = TEXT("動画の寸法または尺が不正です。"); return false;
			}
			return true;
		}
	};

	struct FInputTiming
	{
		FTimespan RawPTS;
		FTimespan EffectivePTS;
		TSharedPtr<IElectraDecoderBitstreamInfo, ESPMode::ThreadSafe> Bitstream;
	};

	bool DecodeTrack(FMovie& Movie, FTrack& Track,
		TFunctionRef<bool(const TSharedPtr<IElectraDecoderOutput, ESPMode::ThreadSafe>&, const FInputTiming&, const TMap<FString, FVariant>&)> Consume,
		FString& Error)
	{
		TMap<FString, FVariant> Options;
		Options.Add(TEXT("max_output_buffers"), FVariant(uint32(8)));
		Options.Add(TEXT("force_cpu_output"), FVariant(int64(1)));
		if (Track.Format.Properties.IsType<Electra::FCodecTypeFormat::FVideo>())
		{
			const auto& Video = Track.Format.Properties.Get<Electra::FCodecTypeFormat::FVideo>();
			Options.Add(TEXT("max_width"), FVariant(Video.Width));
			Options.Add(TEXT("max_height"), FVariant(Video.Height));
		}
		auto& FactoryModule = FModuleManager::LoadModuleChecked<IElectraCodecFactoryModule>(TEXT("ElectraCodecFactory"));
		TMap<FString, FVariant> FormatInfo;
		auto Factory = FactoryModule.GetBestDecoderFactoryForFormat(FormatInfo, Track.Format, Options);
		if (!Factory) { Error = TEXT("デコーダーがありません: ") + Track.Format.RFC6381; return false; }
		auto Decoder = Factory->CreateDecoder(Track.Format, Options);
		if (!Decoder) { Error = TEXT("デコーダーを作成できません。"); return false; }
		ON_SCOPE_EXIT { Decoder->Close(); };
		if (Decoder->GetError().IsSet()) { Error = Decoder->GetError().GetMessage(); return false; }
		auto Processor = Decoder->CreateBitstreamProcessor();
		TMap<FString, FVariant> CSD;
		if (Track.Format.DCR.Num()) CSD.Add(TEXT("dcr"), FVariant(Track.Format.DCR));
		if (Track.Format.CSD.Num()) CSD.Add(TEXT("csd"), FVariant(Track.Format.CSD));
		for (const auto& Box : Track.Format.ExtraBoxes) CSD.Add(MP4Utilities::Printable4CC(Box.Key), FVariant(Box.Value));
		auto Iterator = Track.Samples->CreateIterator();
		if (!Iterator || !Iterator->IsValid()) { Error = TEXT("動画サンプルがありません。"); return false; }
		TMap<uint64, FInputTiming> Timings;
		uint64 User = 0;
		bool More = true;
		bool Draining = false;
		TArray<uint8> Data;
		FElectraDecoderInputAccessUnit AU;
		FInputTiming Timing;
		bool Pending = false;
		double LastProgress = FPlatformTime::Seconds();
		while (true)
		{
			bool Advanced = false;
			auto Status = Decoder->HaveOutput();
			if (Status == IElectraDecoder::EOutputStatus::Error) { Error = Decoder->GetError().GetMessage(); return false; }
			if (Status == IElectraDecoder::EOutputStatus::EndOfData) return true;
			if (Status == IElectraDecoder::EOutputStatus::Available)
			{
				auto Output = Decoder->GetOutput();
				if (!Output) { Error = TEXT("デコード出力がありません。"); return false; }
				FInputTiming OutputTiming;
				if (!Timings.RemoveAndCopyValue(Output->GetUserValue(), OutputTiming)) { Error = TEXT("デコード出力の時刻を照合できません。"); return false; }
				TMap<FString, FVariant> Properties;
				if (Processor) Processor->SetPropertiesOnOutput(Properties, OutputTiming.Bitstream);
				if (!Consume(Output, OutputTiming, Properties)) return false;
				Advanced = true;
			}
			else if (More && Status != IElectraDecoder::EOutputStatus::TryAgainLater)
			{
				if (!Pending)
				{
					const int64 Size = Iterator->GetSampleSize();
					if (Size <= 0 || Size > 256 * 1024 * 1024) { Error = TEXT("動画サンプルのサイズが不正です。"); return false; }
					Data.SetNumUninitialized(Size);
					if (Movie.Reader->ReadData(Data.GetData(), Size, Iterator->GetSampleFileOffset(), {}) != Size) { Error = TEXT("動画サンプルを読み込めません。"); return false; }
					AU = {};
					AU.Data = Data.GetData(); AU.DataSize = Size;
					AU.DTS = Iterator->GetDTS().GetAsTimespan(); AU.PTS = Iterator->GetPTS().GetAsTimespan();
					AU.Duration = Iterator->GetDurationAsTimespan(); AU.UserValue = User;
					AU.Flags = Iterator->IsSyncOrRAPSample() ? EElectraDecoderFlags::IsSyncSample : EElectraDecoderFlags::None;
					Timing = {};
					Timing.RawPTS = AU.PTS; Timing.EffectivePTS = Iterator->GetEffectivePTS().GetAsTimespan();
					if (Processor && Processor->ProcessInputForDecoding(Timing.Bitstream, AU, CSD) == IElectraDecoderBitstreamProcessor::EProcessResult::Error)
					{
						Error = Processor->GetLastError(); return false;
					}
					Pending = true;
				}
				auto InputResult = Decoder->DecodeAccessUnit(AU, CSD);
				if (InputResult == IElectraDecoder::EDecoderError::None)
				{
					Timings.Add(User++, Timing);
					Pending = false; More = !Iterator->IsLast() && Iterator->Next(); Advanced = true;
				}
				else if (InputResult != IElectraDecoder::EDecoderError::NoBuffer) { Error = Decoder->GetError().GetMessage(); return false; }
			}
			else if (!More && !Draining)
			{
				if (Decoder->SendEndOfData() == IElectraDecoder::EDecoderError::Error) { Error = Decoder->GetError().GetMessage(); return false; }
				Draining = true; Advanced = true;
			}
			if (Advanced) LastProgress = FPlatformTime::Seconds();
			else
			{
				if (FPlatformTime::Seconds() - LastProgress > 30.0) { Error = TEXT("デコーダーの出力が停止しました。"); return false; }
				FPlatformProcess::Sleep(0.001f);
			}
		}
	}

#if PLATFORM_WINDOWS
	bool ReadVideoBuffer(const IElectraDecoderVideoOutput& Video, TArray64<uint8>& Bytes, int32& Pitch, int32& PlaneHeight, EPixelFormat& Format, FString& Error)
	{
		auto* Images = static_cast<IElectraDecoderVideoOutputImageBuffers*>(Video.GetPlatformOutputHandle(EElectraDecoderPlatformOutputHandleType::ImageBuffers));
		if (Images && Images->GetNumberOfBuffers() == 1)
		{
			Format = Images->GetBufferFormatByIndex(0);
			Pitch = Images->GetBufferPitchByIndex(0);
			PlaneHeight = Align(Video.GetHeight() + Video.GetCropValues().Top + Video.GetCropValues().Bottom, 2);
			if (auto CPU = Images->GetBufferDataByIndex(0)) { Bytes = *CPU; return true; }
			auto* Resource = static_cast<ID3D12Resource*>(Images->GetBufferTextureByIndex(0));
			if (Resource && Resource->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
			{
				uint8* Data = nullptr;
				if (SUCCEEDED(Resource->Map(0, nullptr, reinterpret_cast<void**>(&Data))))
				{
					const int64 Size = int64(Pitch) * PlaneHeight * 3 / 2;
					Bytes.SetNumUninitialized(Size); FMemory::Memcpy(Bytes.GetData(), Data, Size);
					Resource->Unmap(0, nullptr); return true;
				}
			}
		}
		auto* Sample = static_cast<IMFSample*>(Video.GetPlatformOutputHandle(EElectraDecoderPlatformOutputHandleType::MFSample));
		if (!Sample) { Error = TEXT("CPUへ取得できる映像バッファがありません。"); return false; }
		TRefCountPtr<IMFMediaBuffer> Buffer;
		if (FAILED(Sample->GetBufferByIndex(0, Buffer.GetInitReference()))) { Error = TEXT("映像バッファを取得できません。"); return false; }
		TMap<FString, FVariant> Extra;
		Video.GetExtraValues(Extra);
		Format = EPixelFormat(ElectraDecodersUtil::GetVariantValueSafeI64(Extra, TEXT("pixfmt"), int64(PF_NV12)));
		PlaneHeight = Video.GetHeight() + Video.GetCropValues().Top + Video.GetCropValues().Bottom;
		TRefCountPtr<IMF2DBuffer> Buffer2D;
		if (SUCCEEDED(Buffer->QueryInterface(__uuidof(IMF2DBuffer), reinterpret_cast<void**>(Buffer2D.GetInitReference()))))
		{
			uint8* Data = nullptr; LONG RowPitch = 0;
			if (SUCCEEDED(Buffer2D->Lock2D(&Data, &RowPitch)))
			{
				if (RowPitch <= 0) { Buffer2D->Unlock2D(); Error = TEXT("映像バッファのピッチが不正です。"); return false; }
				Pitch = RowPitch;
				Bytes.SetNumUninitialized(int64(Pitch) * PlaneHeight * 3 / 2);
				FMemory::Memcpy(Bytes.GetData(), Data, Bytes.Num());
				Buffer2D->Unlock2D(); return true;
			}
		}
		uint8* Data = nullptr; DWORD Size = 0;
		if (FAILED(Buffer->Lock(&Data, nullptr, &Size))) { Error = TEXT("映像バッファをCPUへ読み出せません。"); return false; }
		Pitch = Video.GetDecodedWidth() * (Format == PF_P010 ? 2 : 1);
		Bytes.SetNumUninitialized(Size); FMemory::Memcpy(Bytes.GetData(), Data, Size);
		Buffer->Unlock(); return true;
	}
#endif

	bool RGBFrame(const IElectraDecoderVideoOutput& Video, const Electra::FCodecTypeFormat& Codec,
		const TMap<FString, FVariant>& Properties, TArray<uint8>& RGB, int32& Width, int32& Height, FString& Error)
	{
#if PLATFORM_WINDOWS
		if (Video.GetOutputType() != IElectraDecoderVideoOutput::EOutputType::Output) { Error = TEXT("破損した映像フレームです。"); return false; }
		TArray64<uint8> Bytes;
		int32 Pitch = 0, PlaneHeight = 0; EPixelFormat Format = PF_Unknown;
		if (!ReadVideoBuffer(Video, Bytes, Pitch, PlaneHeight, Format, Error)) return false;
		Width = Video.GetWidth() / 2 * 2; Height = Video.GetHeight() / 2 * 2;
		if ((Format != PF_NV12 && Format != PF_P010) || Width < 2 || Height < 2 || Pitch <= 0 || Bytes.Num() < int64(Pitch) * PlaneHeight * 3 / 2)
		{
			Error = TEXT("未対応または不正な映像ピクセル形式です。"); return false;
		}
		TMap<FString, FVariant> Extra; Video.GetExtraValues(Extra);
		const bool LowBits = ElectraDecodersUtil::GetVariantValueSafeDouble(Extra, TEXT("pix_datascale"), 1.0) > 1.0;
		ElectraDecodersUtil::MPEG::FCommonColorimetry Color;
		const auto& Info = Codec.Properties.Get<Electra::FCodecTypeFormat::FVideo>();
		if (Info.OptColorInfo)
		{
			Color.matrix_coeffs = Info.OptColorInfo->matrixCoefficients;
			Color.video_full_range_flag = Info.OptColorInfo->videoFullRangeFlag;
		}
		const TArray<uint8> ColorBytes = ElectraDecodersUtil::GetVariantValueUInt8Array(Properties, IElectraDecoderBitstreamProcessorInfo::CommonColorimetry);
		if (ColorBytes.Num() == sizeof(Color)) FMemory::Memcpy(&Color, ColorBytes.GetData(), sizeof(Color));
		double Kr = 0.299, Kb = 0.114;
		if (Color.matrix_coeffs == 1 || (Color.matrix_coeffs == 2 && Height >= 720)) { Kr = 0.2126; Kb = 0.0722; }
		else if (Color.matrix_coeffs == 9 || Color.matrix_coeffs == 10) { Kr = 0.2627; Kb = 0.0593; }
		const double Kg = 1.0 - Kr - Kb;
		const int32 Bits = Format == PF_NV12 ? 8 : Video.GetNumberOfBits();
		const double Scale = double(1 << (Bits - 8));
		const double YOffset = Color.video_full_range_flag ? 0.0 : 16.0 * Scale;
		const double YRange = Color.video_full_range_flag ? double((1 << Bits) - 1) : 219.0 * Scale;
		const double CRange = Color.video_full_range_flag ? double((1 << Bits) - 1) : 224.0 * Scale;
		const double COffset = double(1 << (Bits - 1));
		const int32 Shift = Format == PF_NV12 || LowBits ? 0 : 16 - Bits;
		const auto Crop = Video.GetCropValues();
		RGB.SetNumUninitialized(int64(Width) * Height * 3);
		ParallelFor(Height, [&](int32 Row)
		{
			const int32 YRow = Row + Crop.Top;
			const uint8* Y = Bytes.GetData() + int64(YRow) * Pitch;
			const uint8* UV = Bytes.GetData() + int64(PlaneHeight) * Pitch + int64(YRow / 2) * Pitch;
			uint8* Destination = RGB.GetData() + int64(Row) * Width * 3;
			for (int32 Column = 0; Column < Width; ++Column)
			{
				const int32 X = Column + Crop.Left;
				double Luma, U, V;
				if (Format == PF_NV12) { Luma = Y[X]; U = UV[X / 2 * 2]; V = UV[X / 2 * 2 + 1]; }
				else { Luma = reinterpret_cast<const uint16*>(Y)[X] >> Shift; U = reinterpret_cast<const uint16*>(UV)[X / 2 * 2] >> Shift; V = reinterpret_cast<const uint16*>(UV)[X / 2 * 2 + 1] >> Shift; }
				Luma = (Luma - YOffset) / YRange; U = (U - COffset) / CRange; V = (V - COffset) / CRange;
				auto Byte = [](double Value) { return uint8(FMath::Clamp(FMath::RoundToInt(Value * 255.0), 0, 255)); };
				*Destination++ = Byte(Luma + 2.0 * (1.0 - Kr) * V);
				*Destination++ = Byte(Luma - 2.0 * Kb * (1.0 - Kb) / Kg * U - 2.0 * Kr * (1.0 - Kr) / Kg * V);
				*Destination++ = Byte(Luma + 2.0 * (1.0 - Kb) * U);
			}
		});
		return true;
#else
		Error = TEXT("この動画取り込みはWindowsで使用してください。"); return false;
#endif
	}

	bool EncodePNG(const TArray<uint8>& RGB, int32 Width, int32 Height, TArray64<uint8>& PNG, FString& Error)
	{
		png_image Image{}; Image.version = PNG_IMAGE_VERSION; Image.width = Width; Image.height = Height;
		Image.format = PNG_FORMAT_RGB; Image.flags = PNG_IMAGE_FLAG_FAST;
		png_alloc_size_t Size = PNG_IMAGE_PNG_SIZE_MAX(Image);
		PNG.SetNumUninitialized(Size);
		if (!png_image_write_to_memory(&Image, PNG.GetData(), &Size, 0, RGB.GetData(), 0, nullptr)) { Error = UTF8_TO_TCHAR(Image.message); png_image_free(&Image); return false; }
		PNG.SetNum(Size); png_image_free(&Image); return true;
	}

	bool ExtractFrames(FMovie& Movie, double Fps, const FString& Folder, const FAMAPResourceLimits& Limits, int32& NumFrames, FString& Error)
	{
		const double RangeStart = FMath::Clamp(Limits.StartSeconds, 0.0, Movie.Info.DurationSeconds);
		const double RangeEnd = (Limits.EndSeconds > RangeStart) ? FMath::Min(Limits.EndSeconds, Movie.Info.DurationSeconds) : Movie.Info.DurationSeconds;
		const double RangeDuration = FMath::Max(1.0 / Fps, RangeEnd - RangeStart);
		const double Count = RangeDuration * Fps;
		if (Count > MAX_int32 - 1) { Error = TEXT("動画のフレーム数が多すぎます。"); return false; }
		const int32 Expected = FMath::Max(1, FMath::RoundToInt(Count));
		const int32 MaxInFlight = FMath::Clamp(Limits.MaxCpuThreads > 0 ? Limits.MaxCpuThreads : 4, 1, 16);
		GVideoTotal.store(Expected + 2); GVideoCurrent.store(0);
		NumFrames = 0;
		TSharedPtr<IElectraDecoderVideoOutput, ESPMode::ThreadSafe> PreviousVideo;
		TMap<FString, FVariant> PreviousProperties;
		TArray<TFuture<FString>> Writes;
		ON_SCOPE_EXIT { for (auto& Write : Writes) Write.Wait(); };
		auto FinishFirst = [&]()
		{
			const FString Message = Writes[0].Get();
			Writes.RemoveAt(0, 1, EAllowShrinking::No);
			if (!Message.IsEmpty()) { Error = Message; return false; }
			return true;
		};
		double PreviousTime = 0.0;
		int32 FixedWidth = 0, FixedHeight = 0;
		auto SaveUntil = [&](double Limit)
		{
			if (GVideoCancel.load())
			{
				Error = TEXT("ユーザーにより中止されました。");
				return false;
			}
			const double LocalLimit = Limit - RangeStart;
			if (LocalLimit <= 0.0) return true;
			const int32 First = NumFrames;
			int32 Next = First;
			while (Next < Expected && double(Next) / Fps < LocalLimit) ++Next;
			if (Next == First) return true;
			FAMAPHardwareInfo Memory;
			AMAPMetaHumanMocap::QueryHardwareInfo(Memory);
			if (Memory.TotalCommitMB > 0 && Memory.TotalCommitMB - Memory.UsedCommitMB < 1024)
			{
				while (Writes.Num() > 0)
				{
					if (!FinishFirst()) return false;
				}
				AMAPMetaHumanMocap::QueryHardwareInfo(Memory);
				const int32 AvailableCommitMB = Memory.TotalCommitMB - Memory.UsedCommitMB;
				if (Memory.TotalCommitMB > 0 && AvailableCommitMB < 1024)
				{
					Error = FString::Printf(TEXT("画像を書き出すためのコミットメモリが不足しています（残り %d MB）。"), AvailableCommitMB);
					return false;
				}
			}
			const bool bRamAboveTarget = Limits.MaxRamMB > 0 && Memory.UsedRamMB >= Limits.MaxRamMB;
			const int32 WriteLimit = bRamAboveTarget ? 1 : MaxInFlight;
			while (Writes.Num() >= WriteLimit)
			{
				if (!FinishFirst()) return false;
			}
			if (bRamAboveTarget || (NumFrames % 10) == 0)
			{
				AMAPMetaHumanMocap::RefreshResourceEnforcement();
			}
			TArray<uint8> RGB;
			int32 Width = 0, Height = 0;
			if (!RGBFrame(*PreviousVideo, Movie.Video.Format, PreviousProperties, RGB, Width, Height, Error)) return false;
			Writes.Add(Async(EAsyncExecution::ThreadPool, [RGB = MoveTemp(RGB), Width, Height, Folder, First, Next]()
			{
				TArray64<uint8> PNG;
				FString Message;
				if (!EncodePNG(RGB, Width, Height, PNG, Message)) return Message;
				for (int32 Index = First + 1; Index <= Next; ++Index)
				{
					if (!FFileHelper::SaveArrayToFile(PNG, *(Folder / FString::Printf(TEXT("frame_%06d.png"), Index))))
					{
						return FString(TEXT("PNGの保存に失敗しました。空き容量と権限を確認してください。"));
					}
					GVideoCurrent.fetch_add(1);
				}
				return FString();
			}));
			NumFrames = Next;
			return true;
		};
		if (!DecodeTrack(Movie, Movie.Video, [&](const auto& Output, const FInputTiming& Timing, const auto& Properties)
		{
			const auto Video = StaticCastSharedPtr<IElectraDecoderVideoOutput>(Output);
			const double Time = (Timing.EffectivePTS + Output->GetPTS() - Timing.RawPTS).GetTotalSeconds();
			if (PreviousVideo)
			{
				if (Time < PreviousTime - 0.000001) { Error = TEXT("映像フレームの時刻順序が不正です。"); return false; }
				if (!SaveUntil((PreviousTime + Time) * 0.5)) return false;
			}
			const int32 Width = Video->GetWidth() / 2 * 2, Height = Video->GetHeight() / 2 * 2;
			PreviousVideo = Video;
			PreviousProperties = Properties;
			if (FixedWidth && (Width != FixedWidth || Height != FixedHeight)) { Error = TEXT("動画途中の解像度変更には対応していません。"); return false; }
			FixedWidth = Width; FixedHeight = Height;
			PreviousTime = Time; return true;
		}, Error)) return false;
		if (!PreviousVideo || !SaveUntil(RangeEnd + 1.0 / Fps) || NumFrames != Expected)
		{
			if (Error.IsEmpty()) Error = TEXT("映像フレームを最後まで抽出できません。"); return false;
		}
		while (Writes.Num()) { if (!FinishFirst()) return false; }
		return true;
	}

	bool ExtractAudio(FMovie& Movie, const FString& WavPath, const FAMAPResourceLimits& Limits, FString& Error)
	{
		if (!Movie.Audio.Samples) return true;
		const double RangeStart = FMath::Clamp(Limits.StartSeconds, 0.0, Movie.Info.DurationSeconds);
		const double RangeEnd = (Limits.EndSeconds > RangeStart) ? FMath::Min(Limits.EndSeconds, Movie.Info.DurationSeconds) : Movie.Info.DurationSeconds;
		const double RangeDuration = FMath::Max(0.01, RangeEnd - RangeStart);
		TArray<float> Mono;
		int32 SampleRate = 0;
		int64 Copied = 0;
		if (!DecodeTrack(Movie, Movie.Audio, [&](const auto& Output, const FInputTiming& Timing, const auto& Properties)
		{
			const auto Audio = StaticCastSharedPtr<IElectraDecoderAudioOutput>(Output);
			if (!SampleRate)
			{
				SampleRate = Audio->GetSampleRate();
				const double Count = RangeDuration * SampleRate;
				if (SampleRate <= 0 || Count > MAX_int32 - 1) { Error = TEXT("音声のサンプル数が不正です。"); return false; }
				Mono.SetNumZeroed(FMath::CeilToInt(Count));
			}
			if (Audio->GetSampleRate() != SampleRate || Audio->GetNumChannels() < 1) { Error = TEXT("音声途中の形式変更には対応していません。"); return false; }
			const int64 Start = FMath::RoundToInt64(((Timing.EffectivePTS + Output->GetPTS() - Timing.RawPTS).GetTotalSeconds() - RangeStart) * SampleRate);
			const int32 Channels = Audio->GetNumChannels();
			for (int32 Frame = 0; Frame < Audio->GetNumFrames(); ++Frame)
			{
				const int64 Index = Start + Frame;
				if (Index < 0 || Index >= Mono.Num()) continue;
				double Value = 0.0;
				for (int32 Channel = 0; Channel < Channels; ++Channel)
				{
					const int32 Offset = Frame * (Audio->IsInterleaved() ? Channels : 1);
					const void* ChannelData = Audio->GetData(Channel);
					if (!ChannelData) { Error = TEXT("音声サンプルがありません。"); return false; }
					Value += Audio->GetSampleFormat() == IElectraDecoderAudioOutput::ESampleFormat::Float
						? static_cast<const float*>(ChannelData)[Offset] : static_cast<const int16*>(ChannelData)[Offset] / 32768.0;
				}
				Mono[Index] = float(Value / Channels); ++Copied;
			}
			return true;
		}, Error)) return false;
		if (!Copied) { Error = TEXT("音声を抽出できません。"); return false; }
		TArray<float> Resampled;
		if (SampleRate == 48000) Resampled = MoveTemp(Mono);
		else
		{
			TUniquePtr<Audio::ISampleRateConverter> Converter(Audio::ISampleRateConverter::CreateSampleRateConverter());
			Converter->Init(float(SampleRate) / 48000.0f, 1);
			Converter->ProcessFullbuffer(Mono.GetData(), Mono.Num(), Resampled);
		}
		const int32 Count = FMath::RoundToInt(RangeDuration * 48000.0);
		if (Count <= 0 || !Resampled.Num()) { Error = TEXT("音声のリサンプルに失敗しました。"); return false; }
		TArray64<uint8> Wav; Wav.SetNumZeroed(44 + int64(Count) * 2);
		auto Write16 = [&](int32 Offset, uint16 Value) { Wav[Offset] = uint8(Value); Wav[Offset + 1] = uint8(Value >> 8); };
		auto Write32 = [&](int32 Offset, uint32 Value) { for (int32 I = 0; I < 4; ++I) Wav[Offset + I] = uint8(Value >> (I * 8)); };
		FMemory::Memcpy(Wav.GetData(), "RIFF", 4); Write32(4, Wav.Num() - 8);
		FMemory::Memcpy(Wav.GetData() + 8, "WAVEfmt ", 8); Write32(16, 16);
		Write16(20, 1); Write16(22, 1); Write32(24, 48000); Write32(28, 96000); Write16(32, 2); Write16(34, 16);
		FMemory::Memcpy(Wav.GetData() + 36, "data", 4); Write32(40, uint32(Count) * 2);
		for (int32 I = 0; I < Count; ++I)
		{
			const float Value = I < Resampled.Num() ? Resampled[I] : 0.0f;
			if (!FMath::IsFinite(Value)) { Error = TEXT("音声サンプルに不正な値があります。"); return false; }
			Write16(44 + I * 2, uint16(int16(FMath::Clamp(FMath::RoundToInt(Value * 32768.0f), -32768, 32767))));
		}
		if (!FFileHelper::SaveArrayToFile(Wav, *WavPath)) { Error = TEXT("WAVの保存に失敗しました。"); return false; }
		return true;
	}

	void ApplyHardWorkingSetLimit(const FAMAPResourceLimits& Limits)
	{
#if PLATFORM_WINDOWS
		if (Limits.MaxRamMB <= 0)
		{
			return;
		}
		FAMAPHardwareInfo Info;
		AMAPMetaHumanMocap::QueryHardwareInfo(Info);
		const int32 OtherRamMB = FMath::Max(0, Info.UsedRamMB - Info.ProcessRamMB);
		const int32 MinAllowedMB = FMath::Min(2048, Limits.MaxRamMB);
		const int32 AllowedProcessMB = FMath::Clamp(Limits.MaxRamMB - OtherRamMB, MinAllowedMB, Limits.MaxRamMB);
		const SIZE_T MaxBytes = static_cast<SIZE_T>(AllowedProcessMB) * 1024ULL * 1024ULL;
		const SIZE_T MinBytes = FMath::Min<SIZE_T>(256ULL * 1024ULL * 1024ULL, MaxBytes / 4);
		constexpr DWORD HardMaxFlags = QUOTA_LIMITS_HARDWS_MAX_ENABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE;
		if (SetProcessWorkingSetSizeEx(GetCurrentProcess(), MinBytes, MaxBytes, HardMaxFlags))
		{
			bWorkingSetApplied = true;
		}
		if (Info.UsedRamMB >= Limits.MaxRamMB)
		{
			K32EmptyWorkingSet(GetCurrentProcess());
		}
#endif
	}
}

void AMAPMetaHumanMocap::QueryHardwareInfo(FAMAPHardwareInfo& OutInfo)
{
	OutInfo = {};
	OutInfo.TotalCpuThreads = FMath::Max(1, FPlatformMisc::NumberOfCoresIncludingHyperthreads());
	const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
	OutInfo.TotalRamMB = static_cast<int32>(MemStats.TotalPhysical / (1024ULL * 1024ULL));
	OutInfo.ProcessRamMB = static_cast<int32>(MemStats.UsedPhysical / (1024ULL * 1024ULL));
	const uint64 SystemUsedRam = MemStats.TotalPhysical > MemStats.AvailablePhysical ? (MemStats.TotalPhysical - MemStats.AvailablePhysical) : 0ULL;
	OutInfo.UsedRamMB = static_cast<int32>(SystemUsedRam / (1024ULL * 1024ULL));
#if PLATFORM_WINDOWS
	PERFORMANCE_INFORMATION MemoryInfo{};
	MemoryInfo.cb = sizeof(MemoryInfo);
	if (K32GetPerformanceInfo(&MemoryInfo, MemoryInfo.cb))
	{
		constexpr uint64 BytesPerMB = 1024ULL * 1024ULL;
		OutInfo.TotalCommitMB = static_cast<int32>(MemoryInfo.CommitLimit * static_cast<uint64>(MemoryInfo.PageSize) / BytesPerMB);
		OutInfo.UsedCommitMB = static_cast<int32>(MemoryInfo.CommitTotal * static_cast<uint64>(MemoryInfo.PageSize) / BytesPerMB);
	}
	IDXGIFactory4* Factory = nullptr;
	if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&Factory))) && Factory)
	{
		SIZE_T BestVram = 0;
		IDXGIAdapter1* BestAdapter = nullptr;
		for (UINT Idx = 0;; ++Idx)
		{
			IDXGIAdapter1* Adapter = nullptr;
			if (Factory->EnumAdapters1(Idx, &Adapter) == DXGI_ERROR_NOT_FOUND)
			{
				break;
			}
			if (!Adapter) continue;
			DXGI_ADAPTER_DESC1 Desc{};
			if (SUCCEEDED(Adapter->GetDesc1(&Desc)) && (Desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
			{
				if (Desc.DedicatedVideoMemory > BestVram)
				{
					BestVram = Desc.DedicatedVideoMemory;
					if (BestAdapter) BestAdapter->Release();
					BestAdapter = Adapter;
					Adapter = nullptr;
				}
			}
			if (Adapter) Adapter->Release();
		}
		if (BestAdapter)
		{
			OutInfo.TotalVramMB = static_cast<int32>(BestVram / (1024ULL * 1024ULL));
			IDXGIAdapter3* Adapter3 = nullptr;
			if (SUCCEEDED(BestAdapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&Adapter3))) && Adapter3)
			{
				DXGI_QUERY_VIDEO_MEMORY_INFO VramInfo{};
				if (SUCCEEDED(Adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &VramInfo)))
				{
					const uint64 AvailableVram = VramInfo.Budget > VramInfo.CurrentUsage ? (VramInfo.Budget - VramInfo.CurrentUsage) : 0ULL;
					const uint64 EffectiveUsed = static_cast<uint64>(BestVram) > AvailableVram ? (static_cast<uint64>(BestVram) - AvailableVram) : static_cast<uint64>(BestVram);
					OutInfo.UsedVramMB = static_cast<int32>(EffectiveUsed / (1024ULL * 1024ULL));
				}
				Adapter3->Release();
			}
			BestAdapter->Release();
		}
		Factory->Release();
	}
#endif
}

FAMAPResourceLimits AMAPMetaHumanMocap::MakeDefaultResourceLimits()
{
	FAMAPHardwareInfo Info;
	QueryHardwareInfo(Info);
	FAMAPResourceLimits Limits;
	Limits.MaxCpuThreads = FMath::Clamp(FMath::RoundToInt(static_cast<float>(Info.TotalCpuThreads) * 0.7f), 1, Info.TotalCpuThreads);
	Limits.MaxRamMB = Info.TotalRamMB > 0
		? FMath::Clamp(FMath::RoundToInt(static_cast<float>(Info.TotalRamMB) * 0.7f), 1024, Info.TotalRamMB)
		: 8192;
	Limits.MaxVramMB = Info.TotalVramMB > 0
		? FMath::Clamp(FMath::RoundToInt(static_cast<float>(Info.TotalVramMB) * 0.7f), 512, Info.TotalVramMB)
		: 0;
	Limits.StartSeconds = 0.0;
	Limits.EndSeconds = 0.0;
	return Limits;
}

void AMAPMetaHumanMocap::SetResourceLimits(const FAMAPResourceLimits& InLimits)
{
	FScopeLock Lock(&GResourceLimitsLock);
	GResourceLimits = InLimits;
	GResourceLimitsInitialized = true;
}

FAMAPResourceLimits AMAPMetaHumanMocap::GetResourceLimits()
{
	FScopeLock Lock(&GResourceLimitsLock);
	if (!GResourceLimitsInitialized)
	{
		GResourceLimits = MakeDefaultResourceLimits();
		GResourceLimitsInitialized = true;
	}
	return GResourceLimits;
}

void AMAPMetaHumanMocap::BeginResourceEnforcement()
{
	const FAMAPResourceLimits Limits = GetResourceLimits();
	FScopeLock EnforceLock(&GEnforceLock);
	++GEnforceRefCount;
	if (GEnforceRefCount == 1)
	{
#if PLATFORM_WINDOWS
		if (Limits.MaxCpuThreads > 0)
		{
			DWORD_PTR ProcMask = 0;
			DWORD_PTR SysMask = 0;
			if (GetProcessAffinityMask(GetCurrentProcess(), &ProcMask, &SysMask) && SysMask != 0)
			{
				GSavedAffinityMask = ProcMask;
				DWORD_PTR TargetMask = 0;
				int32 Count = 0;
				const int32 BitCount = static_cast<int32>(sizeof(DWORD_PTR) * 8);
				for (int32 Bit = 0; Bit < BitCount && Count < Limits.MaxCpuThreads; ++Bit)
				{
					const DWORD_PTR MaskBit = static_cast<DWORD_PTR>(1) << Bit;
					if ((SysMask & MaskBit) != 0)
					{
						TargetMask |= MaskBit;
						++Count;
					}
				}
				if (TargetMask != 0 && SetProcessAffinityMask(GetCurrentProcess(), TargetMask))
				{
					bAffinityApplied = true;
				}
			}
		}
		ApplyHardWorkingSetLimit(Limits);
#endif
	}
	else
	{
#if PLATFORM_WINDOWS
		ApplyHardWorkingSetLimit(Limits);
#endif
	}
	if (Limits.MaxVramMB > 0 && IsInGameThread() && GSavedStreamingPoolMB < 0)
	{
		if (IConsoleVariable* PoolVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
		{
			GSavedStreamingPoolMB = PoolVar->GetInt();
			const int32 TargetPoolMB = FMath::Clamp(Limits.MaxVramMB / 6, 256, FMath::Max(256, GSavedStreamingPoolMB));
			PoolVar->Set(TargetPoolMB, ECVF_SetByCode);
			FlushRenderingCommands();
		}
	}
}

void AMAPMetaHumanMocap::RefreshResourceEnforcement()
{
	const FAMAPResourceLimits Limits = GetResourceLimits();
	FScopeLock EnforceLock(&GEnforceLock);
	if (GEnforceRefCount > 0)
	{
		ApplyHardWorkingSetLimit(Limits);
	}
}

void AMAPMetaHumanMocap::EndResourceEnforcement()
{
	int32 PoolToRestore = -1;
	{
		FScopeLock EnforceLock(&GEnforceLock);
		if (GEnforceRefCount <= 0)
		{
			return;
		}
		--GEnforceRefCount;
		if (GEnforceRefCount > 0)
		{
			return;
		}
#if PLATFORM_WINDOWS
		if (bAffinityApplied)
		{
			SetProcessAffinityMask(GetCurrentProcess(), GSavedAffinityMask);
			bAffinityApplied = false;
			GSavedAffinityMask = 0;
		}
		if (bWorkingSetApplied)
		{
			SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
			bWorkingSetApplied = false;
		}
#endif
		if (GSavedStreamingPoolMB >= 0)
		{
			PoolToRestore = GSavedStreamingPoolMB;
			GSavedStreamingPoolMB = -1;
		}
	}
	if (PoolToRestore >= 0)
	{
		if (IsInGameThread())
		{
			if (IConsoleVariable* PoolVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
			{
				PoolVar->Set(PoolToRestore, ECVF_SetByCode);
				FlushRenderingCommands();
			}
		}
		else
		{
			AsyncTask(ENamedThreads::GameThread, [PoolToRestore]()
			{
				if (IConsoleVariable* PoolVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
				{
					PoolVar->Set(PoolToRestore, ECVF_SetByCode);
					FlushRenderingCommands();
				}
			});
		}
	}
}

void AMAPMetaHumanMocap::GetVideoIngestProgress(int32& Current, int32& Total)
{
	Current = GVideoCurrent.load(); Total = GVideoTotal.load();
}

void AMAPMetaHumanMocap::CancelVideoExtract()
{
	GVideoCancel.store(true);
}

bool AMAPMetaHumanMocap::ExtractVideoToDisk(const FString& VideoPath, double Fps,
	FString& OutWorkDir, FString& OutFramesDir, FString& OutWavPath, int32& OutNumFrames, FString& OutError)
{
	OutWorkDir.Reset(); OutFramesDir.Reset(); OutWavPath.Reset(); OutNumFrames = 0; OutError.Reset();
	GVideoCancel.store(false);
#if PLATFORM_WINDOWS
	if (!FMath::IsFinite(Fps) || Fps < 1.0 || Fps > 120.0) { OutError = TEXT("抽出FPSは1〜120で指定してください。"); return false; }
	const FAMAPResourceLimits Limits = GetResourceLimits();
	FAMAPHardwareInfo HwInfo;
	QueryHardwareInfo(HwInfo);
	if (HwInfo.TotalCommitMB > 0 && (HwInfo.TotalCommitMB - HwInfo.UsedCommitMB) < 1536)
	{
		OutError = FString::Printf(TEXT("仮想メモリ(ページングファイル)の空きが不足しています (%d / %d MB)。"), HwInfo.UsedCommitMB, HwInfo.TotalCommitMB);
		return false;
	}
	BeginResourceEnforcement();
	FMovie Movie;
	const FString Work = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AMAP_MHMC") / FGuid::NewGuid().ToString(EGuidFormats::Digits));
	const FString Frames = Work / TEXT("frames");
	const FString Wav = Work / TEXT("audio.wav");
	bool bSuccess = false;
	ON_SCOPE_EXIT { EndResourceEnforcement(); if (!bSuccess) IFileManager::Get().DeleteDirectory(*Work, false, true); GVideoTotal.store(0); GVideoCurrent.store(0); };
	if (!Movie.Open(VideoPath, OutError)) return false;
	if (!IFileManager::Get().MakeDirectory(*Frames, true)) { OutError = TEXT("変換用フォルダを作成できません。"); return false; }
	if (!ExtractFrames(Movie, Fps, Frames, Limits, OutNumFrames, OutError)) return false;
	if (GVideoCancel.load()) { OutError = TEXT("ユーザーにより中止されました。"); return false; }
	if (!ExtractAudio(Movie, Wav, Limits, OutError)) return false;
	GVideoCurrent.store(OutNumFrames + 1);
	OutWorkDir = Work;
	OutFramesDir = Frames;
	OutWavPath = Movie.Info.bHasAudio ? Wav : FString();
	bSuccess = true;
	return true;
#else
	OutError = TEXT("この動画取り込みはWindowsで使用してください。"); return false;
#endif
}

bool AMAPMetaHumanMocap::ProbeVideo(const FString& VideoPath, FAMAPVideoInfo& OutInfo, FString& OutError)
{
	OutInfo = {}; OutError.Reset();
#if PLATFORM_WINDOWS
	FMovie Movie;
	if (!Movie.Open(VideoPath, OutError)) return false;
	OutInfo = Movie.Info; return true;
#else
	OutError = TEXT("この動画取り込みはWindowsで使用してください。"); return false;
#endif
}

bool AMAPMetaHumanMocap::IngestVideoToFolder(const FString& VideoPath, double Fps,
	const FString& OutFolder, const FString& BaseName, int32& OutNumFrames,
	FString& OutCaptureDataPath, FString& OutImageSourcePath, FString& OutSoundWavePath, FString& OutError)
{
	OutNumFrames = 0; OutCaptureDataPath.Reset(); OutImageSourcePath.Reset(); OutSoundWavePath.Reset(); OutError.Reset();
#if PLATFORM_WINDOWS
	if (!FMath::IsFinite(Fps) || Fps < 1.0 || Fps > 120.0) { OutError = TEXT("抽出FPSは1〜120で指定してください。"); return false; }
	const FAMAPResourceLimits Limits = GetResourceLimits();
	FAMAPHardwareInfo HwInfo;
	QueryHardwareInfo(HwInfo);
	if (HwInfo.TotalCommitMB > 0 && (HwInfo.TotalCommitMB - HwInfo.UsedCommitMB) < 1536)
	{
		OutError = FString::Printf(TEXT("仮想メモリ(ページングファイル)の空きが不足しています (%d / %d MB)。"), HwInfo.UsedCommitMB, HwInfo.TotalCommitMB);
		return false;
	}
	BeginResourceEnforcement();
	FMovie Movie;
	const FString Work = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AMAP_MHMC") / FGuid::NewGuid().ToString(EGuidFormats::Digits));
	const FString Frames = Work / TEXT("frames");
	const FString Wav = Work / TEXT("audio.wav");
	bool bKeepFiles = false;
	ON_SCOPE_EXIT { EndResourceEnforcement(); if (!bKeepFiles) IFileManager::Get().DeleteDirectory(*Work, false, true); GVideoTotal.store(0); GVideoCurrent.store(0); };
	if (!Movie.Open(VideoPath, OutError)) return false;
	if (!IFileManager::Get().MakeDirectory(*Frames, true)) { OutError = TEXT("変換用フォルダを作成できません。"); return false; }
	if (!ExtractFrames(Movie, Fps, Frames, Limits, OutNumFrames, OutError)) return false;
	if (!ExtractAudio(Movie, Wav, Limits, OutError)) return false;
	GVideoCurrent.store(OutNumFrames + 1);
	bKeepFiles = IngestMediaToFolder(Frames, Movie.Info.bHasAudio ? Wav : FString(), Fps, OutNumFrames,
		OutFolder, BaseName, OutCaptureDataPath, OutImageSourcePath, OutSoundWavePath, OutError, true);
	return bKeepFiles;
#else
	OutError = TEXT("この動画取り込みはWindowsで使用してください。"); return false;
#endif
}
