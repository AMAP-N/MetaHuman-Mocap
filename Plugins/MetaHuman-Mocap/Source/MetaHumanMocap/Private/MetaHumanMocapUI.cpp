#include "MetaHumanMocapUI.h"
#include "AMAP_MetaHumanMocap.h"

#include "Animation/AnimSequence.h"
#include "Async/Async.h"
#include "CoreGlobals.h"
#include "DesktopPlatformModule.h"
#include "Editor.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "IDesktopPlatform.h"
#include "Input/DragAndDrop.h"
#include "Misc/Paths.h"
#include "SDropTarget.h"
#include "Styling/AppStyle.h"
#include "Styling/StyleColors.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Templates/UnrealTemplate.h"
#include "ToolMenus.h"
#include "UnrealEdMisc.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "MetaHumanMocapUI"

namespace
{
static TSharedRef<SWidget> MakeSectionHeader(const FString& Title, TSharedPtr<SWidget> RightSlot = nullptr)
{
	TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Title))
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 10))
			.ColorAndOpacity(FStyleColors::ForegroundHeader)
		];

	if (RightSlot.IsValid())
	{
		Row->AddSlot().AutoWidth().VAlign(VAlign_Center)
		[
			RightSlot.ToSharedRef()
		];
	}

	return SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush("DetailsView.CategoryTop"))
		.Padding(FMargin(12.f, 7.f))
		[
			Row
		];
}

static TSharedRef<SWidget> MakeSectionBody(const TSharedRef<SWidget>& Content)
{
	return SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FStyleColors::Panel)
		.Padding(FMargin(14.f, 12.f))
		[
			Content
		];
}

static TSharedRef<SWidget> MakeFormRow(const FString& Label, const TSharedRef<SWidget>& Control)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 12.f, 0.f)
		[
			SNew(SBox).WidthOverride(132.f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(Label))
				.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
				.ColorAndOpacity(FStyleColors::Foreground)
			]
		]
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			Control
		];
}

class SMhmcCheckPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMhmcCheckPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		ChildSlot
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FStyleColors::Recessed)
			.Padding(12.f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeSectionHeader(
						TEXT("依存プラグイン一覧"),
						SNew(STextBlock)
						.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
						.ColorAndOpacity_Lambda([this]() { return ReadyRatio >= 0.999f ? FStyleColors::Success : FStyleColors::Warning; })
						.Text_Lambda([this]() { return FText::FromString(SummaryText); }))
				]
				+ SVerticalBox::Slot().FillHeight(1.f).Padding(0.f, 0.f, 0.f, 10.f)
				[
					MakeSectionBody(
						SNew(SScrollBox)
						+ SScrollBox::Slot()
						[
							SAssignNew(Rows, SVerticalBox)
						])
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBorder)
					.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
					.BorderBackgroundColor(FStyleColors::Header)
					.Padding(FMargin(14.f, 10.f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)
							[
								SNew(SButton)
								.Text(LOCTEXT("Recheck", "再チェック"))
								.OnClicked(this, &SMhmcCheckPanel::OnRecheck)
							]
							+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 8.f, 0.f)
							[
								SNew(SButton)
								.ButtonStyle(FAppStyle::Get(), "PrimaryButton")
								.HAlign(HAlign_Center)
								.Text(LOCTEXT("EnableMissing", "不足プラグインを一括有効化"))
								.IsEnabled_Lambda([this]() { return DisabledNames.Num() > 0; })
								.OnClicked(this, &SMhmcCheckPanel::OnEnableMissing)
							]
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton)
								.Text(LOCTEXT("RestartEditor", "再起動"))
								.IsEnabled_Lambda([this]() { return bNeedsRestart; })
								.OnClicked(this, &SMhmcCheckPanel::OnRestart)
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.AutoWrapText(true)
							.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
							.ColorAndOpacity(FStyleColors::Foreground)
							.Text_Lambda([this]() { return FText::FromString(StatusText); })
						]
					]
				]
			]
		];
		Refresh();
	}

private:
	TSharedPtr<SVerticalBox> Rows;
	TArray<FString> DisabledNames;
	FString SummaryText;
	FString StatusText;
	float ReadyRatio = 0.f;
	bool bNeedsRestart = false;

	void Refresh()
	{
		Rows->ClearChildren();
		DisabledNames.Reset();
		const TArray<FAMAPMarkerlessPluginState> States = AMAPMetaHumanMocap::CheckMarkerlessPlugins();
		int32 EnabledCount = 0;
		int32 MissingCount = 0;
		for (const FAMAPMarkerlessPluginState& S : States)
		{
			FString StateLabel;
			FSlateColor StateColor = FStyleColors::Success;
			if (!S.bInstalled)
			{
				StateLabel = TEXT("未導入");
				StateColor = FStyleColors::Error;
				++MissingCount;
			}
			else if (!S.bEnabled)
			{
				StateLabel = TEXT("無効");
				StateColor = FStyleColors::Warning;
				DisabledNames.Add(S.Name);
			}
			else
			{
				StateLabel = TEXT("有効");
				StateColor = FStyleColors::Success;
				++EnabledCount;
			}
			Rows->AddSlot().AutoHeight().Padding(0.f, 4.f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
				[
					SNew(SBox).WidthOverride(52.f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(StateLabel))
						.Font(FCoreStyle::GetDefaultFontStyle("Bold", 9))
						.ColorAndOpacity(StateColor)
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(S.Friendly))
					.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
					.ColorAndOpacity(FStyleColors::Foreground)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(S.Name))
					.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
					.ColorAndOpacity(FStyleColors::AccentGray)
				]
			];
		}
		const int32 Total = FMath::Max(1, States.Num());
		ReadyRatio = static_cast<float>(EnabledCount) / static_cast<float>(Total);
		SummaryText = FString::Printf(TEXT("%d / %d 有効"), EnabledCount, States.Num());
		if (MissingCount > 0)
		{
			StatusText = FString::Printf(TEXT("未導入が %d 件あります。Epic Games Launcher から導入してください。"), MissingCount);
		}
		else if (DisabledNames.Num() > 0)
		{
			StatusText = TEXT("「不足プラグインを一括有効化」を押して再起動してください。");
		}
		else
		{
			StatusText = TEXT("すべての依存プラグインが有効です。");
		}
	}

	FReply OnRecheck()
	{
		Refresh();
		return FReply::Handled();
	}

	FReply OnEnableMissing()
	{
		FString Err;
		bool bRestart = false;
		const bool bOk = AMAPMetaHumanMocap::EnableMarkerlessPlugins(DisabledNames, bRestart, Err);
		bNeedsRestart = bNeedsRestart || bRestart;
		Refresh();
		if (bOk)
		{
			StatusText = bNeedsRestart ? TEXT("有効化完了。右の「再起動」を押してください。") : TEXT("すべて有効です。");
		}
		else
		{
			StatusText = TEXT("エラー: ") + Err;
		}
		return FReply::Handled();
	}

	FReply OnRestart()
	{
		FUnrealEdMisc::Get().RestartEditor(false);
		return FReply::Handled();
	}
};

class SMhmcRunPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMhmcRunPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		OutFolder = TEXT("/Game/MetaHumanMocap");
		BaseName = TEXT("MHMC_Take01");
		TargetFps = 30.0;
		BodyHeightCm = 170.0f;
		AMAPMetaHumanMocap::QueryHardwareInfo(HardwareInfo);
		ResourceLimits = AMAPMetaHumanMocap::MakeDefaultResourceLimits();
		AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits);
		LastHwRefreshTime = FPlatformTime::Seconds();

		ChildSlot
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FStyleColors::Recessed)
			.Padding(12.f)
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot()
				[
					SNew(SVerticalBox)

					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						SNew(SBorder)
						.Visibility_Lambda([this]() { return bPluginsReady ? EVisibility::Collapsed : EVisibility::Visible; })
						.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
						.BorderBackgroundColor(FStyleColors::Panel)
						.Padding(FMargin(12.f, 8.f))
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
								.ColorAndOpacity(FStyleColors::Warning)
								.Text_Lambda([this]() { return FText::FromString(PluginWarningText); })
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)
							[
								SNew(SButton)
								.Visibility_Lambda([this]() { return DisabledPlugins.Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed; })
								.Text(LOCTEXT("BannerEnable", "不足を有効化"))
								.OnClicked(this, &SMhmcRunPanel::OnQuickEnablePlugins)
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)
							[
								SNew(SButton)
								.Visibility_Lambda([this]() { return bNeedsRestart ? EVisibility::Visible : EVisibility::Collapsed; })
								.Text(LOCTEXT("BannerRestart", "再起動"))
								.OnClicked(this, &SMhmcRunPanel::OnRestartEditor)
							]
						]
					]

					+ SVerticalBox::Slot().AutoHeight()
					[
						MakeSectionHeader(TEXT("入力動画"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						SNew(SDropTarget)
						.bOnlyRecognizeOnDragEnter(true)
						.OnAllowDrop(this, &SMhmcRunPanel::CanDropVideo)
						.OnDropped(this, &SMhmcRunPanel::OnVideoDropped)
						[
							MakeSectionBody(
								SNew(SVerticalBox)
								.IsEnabled_Lambda([this]() { return !IsBusy(); })
								+ SVerticalBox::Slot().AutoHeight()
								[
									MakeFormRow(
										TEXT("動画ファイル"),
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 8.f, 0.f)
										[
											SNew(SEditableTextBox)
											.HintText(LOCTEXT("VideoHint", ".mp4 / .mov をドロップまたは選択"))
											.Text_Lambda([this]() { return FText::FromString(VideoPath); })
											.OnTextCommitted_Lambda([this](const FText& T, ETextCommit::Type)
											{
												SetVideoPath(T.ToString());
											})
										]
										+ SHorizontalBox::Slot().AutoWidth()
										[
											SNew(SButton)
											.Text(LOCTEXT("BrowseBtn", "参照..."))
											.OnClicked(this, &SMhmcRunPanel::OnBrowseVideo)
										])
								]
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(SBox)
									.Padding(FMargin(144.f, 6.f, 0.f, 0.f))
									.Visibility_Lambda([this]() { return (bVideoValid || !ProbeError.IsEmpty()) ? EVisibility::Visible : EVisibility::Collapsed; })
									[
										SNew(STextBlock)
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity_Lambda([this]() { return !ProbeError.IsEmpty() ? FStyleColors::Error : FStyleColors::Foreground; })
										.Text_Lambda([this]() { return FText::FromString(FormatVideoSummary()); })
									]
								])
						]
					]

					+ SVerticalBox::Slot().AutoHeight()
					[
						MakeSectionHeader(TEXT("生成設定"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						MakeSectionBody(
							SNew(SVerticalBox)
							.IsEnabled_Lambda([this]() { return !IsBusy(); })
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
							[
								MakeFormRow(
									TEXT("出力フォルダ"),
									SNew(SEditableTextBox)
									.Text_Lambda([this]() { return FText::FromString(OutFolder); })
									.OnTextChanged_Lambda([this](const FText& T) { OutFolder = T.ToString(); }))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
							[
								MakeFormRow(
									TEXT("アセット名"),
									SNew(SEditableTextBox)
									.Text_Lambda([this]() { return FText::FromString(BaseName); })
									.OnTextChanged_Lambda([this](const FText& T) { BaseName = T.ToString(); }))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
							[
								MakeFormRow(
									TEXT("フレームレート / 区間"),
									SNew(SHorizontalBox)
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 16.f, 0.f)
									[
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)
										[
											SNew(STextBlock)
											.Text(LOCTEXT("FpsLbl", "FPS"))
											.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
											.ColorAndOpacity(FStyleColors::Foreground)
										]
										+ SHorizontalBox::Slot().AutoWidth()
										[
											SNew(SBox).WidthOverride(76.f)
											[
												SNew(SSpinBox<double>)
												.MinValue(1.0).MaxValue(240.0)
												.Value_Lambda([this]() { return TargetFps; })
												.OnValueChanged_Lambda([this](double V) { TargetFps = V; })
											]
										]
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 16.f, 0.f)
									[
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)
										[
											SNew(STextBlock)
											.Text(LOCTEXT("StartSecLbl", "開始秒"))
											.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
											.ColorAndOpacity(FStyleColors::Foreground)
										]
										+ SHorizontalBox::Slot().AutoWidth()
										[
											SNew(SBox).WidthOverride(84.f)
											[
												SNew(SSpinBox<double>)
												.MinValue(0.0)
												.MaxValue_Lambda([this]() { return bVideoValid ? FMath::Max(0.0, VideoInfo.DurationSeconds) : 36000.0; })
												.Value_Lambda([this]() { return ResourceLimits.StartSeconds; })
												.OnValueChanged_Lambda([this](double V) { ResourceLimits.StartSeconds = V; AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits); })
											]
										]
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
									[
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)
										[
											SNew(STextBlock)
											.Text(LOCTEXT("EndSecLbl", "終了秒 (0で末尾まで)"))
											.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
											.ColorAndOpacity(FStyleColors::Foreground)
										]
										+ SHorizontalBox::Slot().AutoWidth()
										[
											SNew(SBox).WidthOverride(84.f)
											[
												SNew(SSpinBox<double>)
												.MinValue(0.0)
												.MaxValue_Lambda([this]() { return bVideoValid ? FMath::Max(0.0, VideoInfo.DurationSeconds) : 36000.0; })
												.Value_Lambda([this]() { return ResourceLimits.EndSeconds; })
												.OnValueChanged_Lambda([this](double V) { ResourceLimits.EndSeconds = V; AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits); })
											]
										]
									])
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								MakeFormRow(
									TEXT("トラッキング"),
									SNew(SHorizontalBox)
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 18.f, 0.f)
									[
										SNew(SCheckBox)
										.IsChecked_Lambda([this]() { return bFaceTracking ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
										.OnCheckStateChanged_Lambda([this](ECheckBoxState S) { bFaceTracking = (S == ECheckBoxState::Checked); })
										[
											SNew(STextBlock).Text(LOCTEXT("FaceOpt", "表情トラッキング"))
										]
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 18.f, 0.f)
									[
										SNew(SCheckBox)
										.IsChecked_Lambda([this]() { return bFootLocking ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
										.OnCheckStateChanged_Lambda([this](ECheckBoxState S) { bFootLocking = (S == ECheckBoxState::Checked); })
										[
											SNew(STextBlock).Text(LOCTEXT("FootOpt", "足固定"))
										]
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
									[
										SNew(SCheckBox)
										.IsChecked_Lambda([this]() { return bAutoBodyHeight ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
										.OnCheckStateChanged_Lambda([this](ECheckBoxState S) { bAutoBodyHeight = (S == ECheckBoxState::Checked); })
										[
											SNew(STextBlock).Text(LOCTEXT("AutoHeightOpt", "身長自動推定"))
										]
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)
									[
										SNew(SBox).WidthOverride(76.f)
										[
											SNew(SSpinBox<float>)
											.IsEnabled_Lambda([this]() { return !bAutoBodyHeight; })
											.MinValue(50.f).MaxValue(250.f)
											.Value_Lambda([this]() { return BodyHeightCm; })
											.OnValueChanged_Lambda([this](float V) { BodyHeightCm = V; })
										]
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
									[
										SNew(STextBlock)
										.Text(LOCTEXT("CmUnit", "cm"))
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity(FStyleColors::AccentGray)
									])
							])
					]

					+ SVerticalBox::Slot().AutoHeight()
					[
						MakeSectionHeader(
							TEXT("リソース制限"),
							SNew(SButton)
							.IsEnabled_Lambda([this]() { return !IsBusy(); })
							.Text(LOCTEXT("ResetDefault70", "70% 既定値"))
							.OnClicked(this, &SMhmcRunPanel::OnResetLimits70))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						MakeSectionBody(
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
							[
								SNew(STextBlock)
								.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
								.ColorAndOpacity_Lambda([this]() { return GetHardwareStatusColor(); })
								.Text_Lambda([this]() { return FText::FromString(FormatHardwareSummary()); })
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								.IsEnabled_Lambda([this]() { return !IsBusy(); })
								+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 10.f, 0.f)
								[
									SNew(SVerticalBox)
									+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 4.f)
									[
										SNew(STextBlock)
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity(FStyleColors::Foreground)
										.Text_Lambda([this]() { return FText::FromString(FString::Printf(TEXT("CPU スレッド上限 (最大 %d)"), HardwareInfo.TotalCpuThreads)); })
									]
									+ SVerticalBox::Slot().AutoHeight()
									[
										SNew(SSpinBox<int32>)
										.MinValue(1)
										.MaxValue_Lambda([this]() { return FMath::Max(1, HardwareInfo.TotalCpuThreads); })
										.Value_Lambda([this]() { return ResourceLimits.MaxCpuThreads; })
										.OnValueChanged_Lambda([this](int32 V) { ResourceLimits.MaxCpuThreads = V; AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits); })
									]
								]
								+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 10.f, 0.f)
								[
									SNew(SVerticalBox)
									+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 4.f)
									[
										SNew(STextBlock)
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity(FStyleColors::Foreground)
										.Text_Lambda([this]() { return FText::FromString(FString::Printf(TEXT("RAM 上限 MB (最大 %d)"), HardwareInfo.TotalRamMB)); })
									]
									+ SVerticalBox::Slot().AutoHeight()
									[
										SNew(SSpinBox<int32>)
										.MinValue(1024)
										.MaxValue_Lambda([this]() { return FMath::Max(1024, HardwareInfo.TotalRamMB); })
										.Value_Lambda([this]() { return ResourceLimits.MaxRamMB; })
										.OnValueChanged_Lambda([this](int32 V) { ResourceLimits.MaxRamMB = V; AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits); })
									]
								]
								+ SHorizontalBox::Slot().FillWidth(1.f)
								[
									SNew(SVerticalBox)
									+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 4.f)
									[
										SNew(STextBlock)
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity(FStyleColors::Foreground)
										.Text_Lambda([this]() { return FText::FromString(FString::Printf(TEXT("VRAM プール上限 MB (最大 %d)"), HardwareInfo.TotalVramMB)); })
									]
									+ SVerticalBox::Slot().AutoHeight()
									[
										SNew(SSpinBox<int32>)
										.MinValue(512)
										.MaxValue_Lambda([this]() { return FMath::Max(512, HardwareInfo.TotalVramMB); })
										.IsEnabled_Lambda([this]() { return HardwareInfo.TotalVramMB > 0; })
										.Value_Lambda([this]() { return ResourceLimits.MaxVramMB; })
										.OnValueChanged_Lambda([this](int32 V) { ResourceLimits.MaxVramMB = V; AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits); })
									]
								]
							])
					]

					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBorder)
						.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
						.BorderBackgroundColor(FStyleColors::Header)
						.Padding(FMargin(14.f, 12.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.f)
								[
									SNew(SBox).HeightOverride(32.f)
									[
										SNew(SButton)
										.ButtonStyle(FAppStyle::Get(), "PrimaryButton")
										.HAlign(HAlign_Center).VAlign(VAlign_Center)
										.IsEnabled_Lambda([this]() { return !IsBusy() && bPluginsReady && bVideoValid; })
										.Text_Lambda([this]() { return IsBusy() ? LOCTEXT("RunAllBusy", "処理中...") : LOCTEXT("RunAllPrimary", "アニメーションを生成"); })
										.OnClicked(this, &SMhmcRunPanel::OnRunAll)
									]
								]
								+ SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)
								[
									SNew(SBox).HeightOverride(32.f).WidthOverride(88.f)
									.Visibility_Lambda([this]() { return CanCancelJob() ? EVisibility::Visible : EVisibility::Collapsed; })
									[
										SNew(SButton)
										.HAlign(HAlign_Center).VAlign(VAlign_Center)
										.Text(LOCTEXT("CancelBtn", "中止"))
										.OnClicked(this, &SMhmcRunPanel::OnCancelJob)
									]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
							[
								SNew(SVerticalBox)
								.Visibility_Lambda([this]() { return (IsBusy() || ProgressPercent == 100) ? EVisibility::Visible : EVisibility::Collapsed; })
								+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 4.f)
								[
									SNew(SHorizontalBox)
									+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
									[
										SNew(STextBlock)
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity(FStyleColors::Foreground)
										.Text_Lambda([this]() { return FText::FromString(ProgressTitle); })
									]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
									[
										SNew(STextBlock)
										.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
										.ColorAndOpacity(FStyleColors::AccentGray)
										.Text_Lambda([this]() { return FText::AsPercent(ProgressPercent / 100.0); })
									]
								]
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(SBox).HeightOverride(6.f)
									[
										SNew(SProgressBar)
										.Percent_Lambda([this]() { return TOptional<float>(ProgressPercent / 100.f); })
										.FillColorAndOpacity(FStyleColors::Primary)
									]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
							[
								SNew(STextBlock)
								.AutoWrapText(true)
								.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
								.ColorAndOpacity_Lambda([this]() { return bLastError ? FStyleColors::Error : (LastAnimSeq.IsValid() ? FStyleColors::Success : FStyleColors::Foreground); })
								.Text_Lambda([this]() { return FText::FromString(StatusMessage); })
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
							[
								SNew(SHorizontalBox)
								.Visibility_Lambda([this]() { return LastAnimSeq.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
								+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 4.f, 8.f, 0.f)
								[
									SNew(SButton)
									.HAlign(HAlign_Center)
									.Text(LOCTEXT("SyncCB", "コンテンツブラウザで表示"))
									.OnClicked(this, &SMhmcRunPanel::OnSyncBrowser)
								]
								+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 4.f, 0.f, 0.f)
								[
									SNew(SButton)
									.ButtonStyle(FAppStyle::Get(), "PrimaryButton")
									.HAlign(HAlign_Center)
									.Text(LOCTEXT("OpenAsset", "アニメーションを開く"))
									.OnClicked(this, &SMhmcRunPanel::OnOpenAsset)
								]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SExpandableArea)
								.InitiallyCollapsed(true)
								.HeaderContent()
								[
									SNew(STextBlock)
									.Text(LOCTEXT("AdvSteps", "詳細操作"))
									.Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
									.ColorAndOpacity(FStyleColors::AccentGray)
								]
								.BodyContent()
								[
									SNew(SHorizontalBox)
									+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 6.f, 6.f, 0.f)
									[
										SNew(SButton)
										.HAlign(HAlign_Center)
										.IsEnabled_Lambda([this]() { return !IsBusy() && bPluginsReady && bVideoValid; })
										.Text(LOCTEXT("Step1Btn", "1. 動画取り込み"))
										.OnClicked(this, &SMhmcRunPanel::OnStepIngest)
									]
									+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 6.f, 6.f, 0.f)
									[
										SNew(SButton)
										.HAlign(HAlign_Center)
										.IsEnabled_Lambda([this]() { return !IsBusy() && bPluginsReady && !CaptureDataPath.IsEmpty(); })
										.Text(LOCTEXT("Step2Btn", "2. Performance作成"))
										.OnClicked(this, &SMhmcRunPanel::OnStepPrepare)
									]
									+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 6.f, 0.f, 0.f)
									[
										SNew(SButton)
										.HAlign(HAlign_Center)
										.IsEnabled_Lambda([this]() { return !IsBusy() && bPluginsReady && !PerformancePath.IsEmpty(); })
										.Text(LOCTEXT("Step3Btn", "3. 解析・書き出し"))
										.OnClicked(this, &SMhmcRunPanel::OnStepProcess)
									]
								]
							]
						]
					]
				]
			]
		];

		RefreshPluginBanner();
		RegisterActiveTimer(0.15f, FWidgetActiveTimerDelegate::CreateSP(this, &SMhmcRunPanel::OnProgressTick));
	}

private:
	enum class EJobPhase : uint8
	{
		Idle,
		ExtractingVideo,
		RunningPipeline,
		UpdatingAssets
	};

	static constexpr int32 ExtractionEndPercent = 30;
	static constexpr int32 AnalysisStartPercent = 40;
	static constexpr int32 AnalysisEndPercent = 95;

	EJobPhase JobPhase = EJobPhase::Idle;
	bool bChainAll = false;
	int32 ProgressPercent = 0;
	FString ProgressTitle;
	double LastHwRefreshTime = 0.0;

	bool IsBusy() const { return JobPhase != EJobPhase::Idle; }
	bool CanCancelJob() const { return JobPhase == EJobPhase::ExtractingVideo || JobPhase == EJobPhase::RunningPipeline; }
	TArray<FString> DisabledPlugins;
	FString PluginWarningText;
	bool bPluginsReady = false;
	bool bNeedsRestart = false;

	FString VideoPath;
	FAMAPVideoInfo VideoInfo;
	bool bVideoValid = false;
	FString ProbeError;

	FString OutFolder;
	FString BaseName;
	double TargetFps = 30.0;
	float BodyHeightCm = 170.0f;
	bool bFaceTracking = false;
	bool bFootLocking = true;
	bool bAutoBodyHeight = true;
	FAMAPHardwareInfo HardwareInfo;
	FAMAPResourceLimits ResourceLimits;

	int32 IngestedFrames = 0;
	FString CaptureDataPath;
	FString PerformancePath;
	FString AnimPath;
	TWeakObjectPtr<UAnimSequence> LastAnimSeq;
	FString StatusMessage = TEXT("動画ファイルを選択すると実行できます。");
	bool bLastError = false;

	void RefreshPluginBanner()
	{
		DisabledPlugins.Reset();
		const TArray<FAMAPMarkerlessPluginState> States = AMAPMetaHumanMocap::CheckMarkerlessPlugins();
		int32 Missing = 0;
		for (const FAMAPMarkerlessPluginState& S : States)
		{
			if (!S.bInstalled) { ++Missing; }
			else if (!S.bEnabled) { DisabledPlugins.Add(S.Name); }
		}
		bPluginsReady = (Missing == 0 && DisabledPlugins.Num() == 0);
		if (bPluginsReady)
		{
			PluginWarningText.Reset();
		}
		else if (Missing > 0)
		{
			PluginWarningText = FString::Printf(TEXT("未導入プラグインが %d 件あります（ツール → MetaHuman-Mocap → 依存関係）"), Missing);
		}
		else
		{
			PluginWarningText = FString::Printf(TEXT("無効な依存プラグインが %d 件あります"), DisabledPlugins.Num());
		}
	}

	FString FormatVideoSummary() const
	{
		if (bVideoValid)
		{
			return FString::Printf(TEXT("%d x %d  |  %.2f fps  |  %.1f 秒  |  %s"),
				VideoInfo.Width, VideoInfo.Height, VideoInfo.Fps, VideoInfo.DurationSeconds,
				VideoInfo.bHasAudio ? TEXT("音声あり") : TEXT("音声なし"));
		}
		return ProbeError;
	}

	void RefreshHardwareInfo()
	{
		AMAPMetaHumanMocap::QueryHardwareInfo(HardwareInfo);
	}

	FString FormatHardwareSummary() const
	{
		const FString VramPart = HardwareInfo.TotalVramMB > 0
			? FString::Printf(TEXT("VRAM %d / 上限 %d MB (最大 %d)"), HardwareInfo.UsedVramMB, ResourceLimits.MaxVramMB, HardwareInfo.TotalVramMB)
			: TEXT("VRAM 未検出");
		const FString CommitPart = HardwareInfo.TotalCommitMB > 0
			? FString::Printf(TEXT("  |  仮想 %d / %d MB"), HardwareInfo.UsedCommitMB, HardwareInfo.TotalCommitMB)
			: TEXT("");
		return FString::Printf(TEXT("CPU %d / %d  |  RAM 全体 %d / 上限 %d MB (UE %d MB)%s  |  %s"),
			ResourceLimits.MaxCpuThreads, HardwareInfo.TotalCpuThreads,
			HardwareInfo.UsedRamMB, ResourceLimits.MaxRamMB, HardwareInfo.ProcessRamMB,
			*CommitPart,
			*VramPart);
	}

	FSlateColor GetHardwareStatusColor() const
	{
		if (HardwareInfo.TotalCommitMB > 0 && HardwareInfo.TotalCommitMB - HardwareInfo.UsedCommitMB < 1536)
		{
			return FStyleColors::Error;
		}
		const bool bRamAboveTarget = ResourceLimits.MaxRamMB > 0 && HardwareInfo.UsedRamMB >= ResourceLimits.MaxRamMB;
		const bool bVramAboveTarget = ResourceLimits.MaxVramMB > 0 && HardwareInfo.TotalVramMB > 0 && HardwareInfo.UsedVramMB >= ResourceLimits.MaxVramMB;
		return (bRamAboveTarget || bVramAboveTarget) ? FStyleColors::Warning : FStyleColors::Foreground;
	}

	FReply OnResetLimits70()
	{
		RefreshHardwareInfo();
		const double SavedStart = ResourceLimits.StartSeconds;
		const double SavedEnd = ResourceLimits.EndSeconds;
		ResourceLimits = AMAPMetaHumanMocap::MakeDefaultResourceLimits();
		ResourceLimits.StartSeconds = SavedStart;
		ResourceLimits.EndSeconds = SavedEnd;
		AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits);
		return FReply::Handled();
	}

	void SetVideoPath(const FString& InPath)
	{
		if (IsBusy())
		{
			return;
		}
		VideoPath = InPath.TrimStartAndEnd();
		bVideoValid = false;
		ProbeError.Reset();
		CaptureDataPath.Reset();
		PerformancePath.Reset();
		LastAnimSeq.Reset();
		ProgressPercent = 0;
		if (!VideoPath.IsEmpty())
		{
			BaseName = FPaths::GetBaseFilename(VideoPath);
			FString Err;
			if (AMAPMetaHumanMocap::ProbeVideo(VideoPath, VideoInfo, Err))
			{
				bVideoValid = true;
				if (VideoInfo.Fps > 0.0)
				{
					TargetFps = VideoInfo.Fps;
				}
				ResourceLimits.StartSeconds = 0.0;
				ResourceLimits.EndSeconds = VideoInfo.DurationSeconds;
				AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits);
				bLastError = false;
				StatusMessage = TEXT("準備完了。「アニメーションを生成」を押してください。");
			}
			else
			{
				ProbeError = Err.IsEmpty() ? TEXT("読み込み不可") : Err;
				bLastError = true;
				StatusMessage = ProbeError;
			}
		}
	}

	FReply OnQuickEnablePlugins()
	{
		FString Err;
		bool bRestart = false;
		AMAPMetaHumanMocap::EnableMarkerlessPlugins(DisabledPlugins, bRestart, Err);
		bNeedsRestart = bNeedsRestart || bRestart;
		RefreshPluginBanner();
		if (!Err.IsEmpty())
		{
			bLastError = true;
			StatusMessage = Err;
		}
		return FReply::Handled();
	}

	FReply OnRestartEditor()
	{
		FUnrealEdMisc::Get().RestartEditor(false);
		return FReply::Handled();
	}

	bool CanDropVideo(TSharedPtr<FDragDropOperation> Operation) const
	{
		if (IsBusy() || !Operation.IsValid() || !Operation->IsOfType<FExternalDragOperation>())
		{
			return false;
		}
		const TSharedPtr<FExternalDragOperation> Files = StaticCastSharedPtr<FExternalDragOperation>(Operation);
		if (!Files->HasFiles() || Files->GetFiles().Num() != 1)
		{
			return false;
		}
		const FString Extension = FPaths::GetExtension(Files->GetFiles()[0]);
		return Extension.Equals(TEXT("mp4"), ESearchCase::IgnoreCase) || Extension.Equals(TEXT("mov"), ESearchCase::IgnoreCase);
	}

	FReply OnVideoDropped(const FGeometry&, const FDragDropEvent& Event)
	{
		if (!CanDropVideo(Event.GetOperation()))
		{
			return FReply::Unhandled();
		}
		SetVideoPath(Event.GetOperationAs<FExternalDragOperation>()->GetFiles()[0]);
		return FReply::Handled();
	}

	FReply OnBrowseVideo()
	{
		IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
		if (!DesktopPlatform)
		{
			return FReply::Handled();
		}
		TArray<FString> Files;
		const bool bOk = DesktopPlatform->OpenFileDialog(
			FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr),
			TEXT("動画ファイルを選択"),
			TEXT(""),
			TEXT(""),
			TEXT("Video Files (*.mp4;*.mov)|*.mp4;*.mov|All Files (*.*)|*.*"),
			EFileDialogFlags::None,
			Files);
		if (bOk && Files.Num() > 0)
		{
			SetVideoPath(Files[0]);
		}
		return FReply::Handled();
	}

	void UpdateFrameProgress(int32 Current, int32 Total, int32 StartPercent, int32 EndPercent)
	{
		if (Total > 0)
		{
			const double FrameRatio = FMath::Clamp(static_cast<double>(Current) / Total, 0.0, 1.0);
			const int32 StageProgress = StartPercent + FMath::FloorToInt(FrameRatio * (EndPercent - StartPercent));
			ProgressPercent = FMath::Max(ProgressPercent, StageProgress);
		}
	}

	void CompleteProgress()
	{
		ProgressPercent = 100;
		ProgressTitle = TEXT("完了");
		JobPhase = EJobPhase::Idle;
	}

	EActiveTimerReturnType OnProgressTick(double InCurrentTime, float InDeltaTime)
	{
		const double Now = FPlatformTime::Seconds();
		if (!CanCancelJob())
		{
			if ((Now - LastHwRefreshTime) >= 1.0)
			{
				LastHwRefreshTime = Now;
				RefreshHardwareInfo();
			}
			return EActiveTimerReturnType::Continue;
		}
		LastHwRefreshTime = Now;
		RefreshHardwareInfo();
		if (JobPhase == EJobPhase::ExtractingVideo)
		{
			int32 Cur = 0, Tot = 0;
			AMAPMetaHumanMocap::GetVideoIngestProgress(Cur, Tot);
			UpdateFrameProgress(Cur, Tot, 0, bChainAll ? ExtractionEndPercent : 95);
		}
		else if (JobPhase == EJobPhase::RunningPipeline)
		{
			int32 Cur = 0, Tot = 0;
			AMAPMetaHumanMocap::GetProcessingProgress(Cur, Tot);
			UpdateFrameProgress(Cur, Tot, bChainAll ? AnalysisStartPercent : 0, AnalysisEndPercent);
			bool bFinished = false;
			bool bAborted = false;
			FString PollErr;
			AMAPMetaHumanMocap::PollProcessPerformanceAsync(bFinished, bAborted, PollErr);
			if (bFinished)
			{
				bChainAll = false;
				if (bAborted)
				{
					JobPhase = EJobPhase::Idle;
					bLastError = true;
					StatusMessage = PollErr.IsEmpty() ? TEXT("解析を中止しました。") : PollErr;
					return EActiveTimerReturnType::Continue;
				}
				JobPhase = EJobPhase::UpdatingAssets;
				ProgressPercent = AnalysisEndPercent;
				ProgressTitle = TEXT("アニメーション書き出し中");
				FString MeshPath;
				FString ExportErr;
				UAnimSequence* Seq = nullptr;
				{
					const TGuardValue<bool> SuppressEngineProgress(GIsSilent, true);
					Seq = AMAPMetaHumanMocap::ExportProcessedPerformance(PerformancePath, OutFolder, BaseName, bFaceTracking, MeshPath, AnimPath, ExportErr);
				}
				RefreshHardwareInfo();
				if (!Seq)
				{
					JobPhase = EJobPhase::Idle;
					bLastError = true;
					StatusMessage = TEXT("書き出し失敗: ") + ExportErr;
				}
				else
				{
					LastAnimSeq = Seq;
					bLastError = false;
					StatusMessage = TEXT("作成完了  ") + AnimPath;
					CompleteProgress();
				}
			}
		}
		return EActiveTimerReturnType::Continue;
	}

	void StartIngestAsync(bool bInChainAll)
	{
		if (IsBusy())
		{
			return;
		}
		AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits);
		JobPhase = EJobPhase::ExtractingVideo;
		bChainAll = bInChainAll;
		bLastError = false;
		LastAnimSeq.Reset();
		ProgressPercent = 0;
		ProgressTitle = TEXT("動画フレーム抽出中");
		StatusMessage = TEXT("動画からフレームと音声を抽出しています...");

		const FString CapVideoPath = VideoPath;
		const double CapFps = TargetFps;
		const FString CapOutFolder = OutFolder;
		const FString CapBaseName = BaseName;
		TWeakPtr<SMhmcRunPanel> WeakSelf = StaticCastSharedRef<SMhmcRunPanel>(AsShared());

		Async(EAsyncExecution::ThreadPool, [WeakSelf, CapVideoPath, CapFps, CapOutFolder, CapBaseName]()
		{
			FString WorkDir, FramesDir, WavPath, Err;
			int32 ExtractedFrames = 0;
			const bool bOk = AMAPMetaHumanMocap::ExtractVideoToDisk(CapVideoPath, CapFps, WorkDir, FramesDir, WavPath, ExtractedFrames, Err);

			AsyncTask(ENamedThreads::GameThread, [WeakSelf, bOk, WorkDir, FramesDir, WavPath, ExtractedFrames, Err, CapFps, CapOutFolder, CapBaseName]()
			{
				TSharedPtr<SMhmcRunPanel> Self = WeakSelf.Pin();
				if (!Self.IsValid())
				{
					if (!WorkDir.IsEmpty())
					{
						IFileManager::Get().DeleteDirectory(*WorkDir, false, true);
					}
					return;
				}
				Self->RefreshHardwareInfo();
				if (!bOk)
				{
					Self->JobPhase = EJobPhase::Idle;
					Self->bChainAll = false;
					Self->bLastError = true;
					Self->StatusMessage = TEXT("動画取り込み失敗: ") + Err;
					return;
				}
				Self->JobPhase = EJobPhase::UpdatingAssets;
				Self->ProgressPercent = Self->bChainAll ? ExtractionEndPercent : 95;
				Self->ProgressTitle = TEXT("動画素材を取り込み中");
				FString ImageSourcePath, SoundWavePath, MediaErr;
				bool bIngestOk;
				{
					const TGuardValue<bool> SuppressEngineProgress(GIsSilent, true);
					bIngestOk = AMAPMetaHumanMocap::IngestMediaToFolder(
						FramesDir, WavPath, CapFps, ExtractedFrames,
						CapOutFolder, CapBaseName,
						Self->CaptureDataPath, ImageSourcePath, SoundWavePath, MediaErr, true);
				}
				if (!bIngestOk)
				{
					if (!WorkDir.IsEmpty())
					{
						IFileManager::Get().DeleteDirectory(*WorkDir, false, true);
					}
					Self->JobPhase = EJobPhase::Idle;
					Self->bChainAll = false;
					Self->bLastError = true;
					Self->StatusMessage = TEXT("CaptureData 作成失敗: ") + MediaErr;
					return;
				}
				Self->IngestedFrames = ExtractedFrames;
				Self->bLastError = false;
				Self->StatusMessage = FString::Printf(TEXT("取り込み完了 (%d フレーム)  %s"), ExtractedFrames, *Self->CaptureDataPath);

				if (Self->bChainAll)
				{
					Self->ProgressTitle = TEXT("解析を準備中");
					if (!Self->RunPrepare())
					{
						Self->JobPhase = EJobPhase::Idle;
						Self->bChainAll = false;
						return;
					}
					Self->StartProcessAsync();
				}
				else
				{
					Self->CompleteProgress();
				}
			});
		});
	}

	bool RunPrepare()
	{
		const TGuardValue<bool> SuppressEngineProgress(GIsSilent, true);
		AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits);
		FString PreviewPath;
		FString Err;
		if (!AMAPMetaHumanMocap::PreparePerformance(CaptureDataPath, OutFolder, BaseName, IngestedFrames, bFaceTracking, bFootLocking, bAutoBodyHeight, BodyHeightCm, FString(), PerformancePath, PreviewPath, Err))
		{
			bLastError = true;
			StatusMessage = TEXT("Performance 作成失敗: ") + Err;
			return false;
		}
		bLastError = false;
		StatusMessage = TEXT("Performance 準備完了  ") + PerformancePath;
		return true;
	}

	void StartProcessAsync()
	{
		JobPhase = EJobPhase::UpdatingAssets;
		ProgressPercent = bChainAll ? AnalysisStartPercent : 0;
		ProgressTitle = TEXT("MetaHuman 解析中");
		AMAPMetaHumanMocap::SetResourceLimits(ResourceLimits);
		FString Err;
		if (!AMAPMetaHumanMocap::StartProcessPerformanceAsync(PerformancePath, Err))
		{
			JobPhase = EJobPhase::Idle;
			bChainAll = false;
			RefreshHardwareInfo();
			bLastError = true;
			StatusMessage = TEXT("解析開始失敗: ") + Err;
			return;
		}
		JobPhase = EJobPhase::RunningPipeline;
		bLastError = false;
		StatusMessage = TEXT("MetaHuman パイプラインで解析しています...");
	}

	FReply OnCancelJob()
	{
		if (JobPhase == EJobPhase::ExtractingVideo)
		{
			AMAPMetaHumanMocap::CancelVideoExtract();
			StatusMessage = TEXT("動画抽出を中止しています...");
		}
		else if (JobPhase == EJobPhase::RunningPipeline)
		{
			AMAPMetaHumanMocap::CancelProcessPerformanceAsync();
			StatusMessage = TEXT("解析を中止しています...");
		}
		return FReply::Handled();
	}

	FReply OnStepIngest()
	{
		StartIngestAsync(false);
		return FReply::Handled();
	}

	FReply OnStepPrepare()
	{
		JobPhase = EJobPhase::UpdatingAssets;
		ProgressPercent = 0;
		ProgressTitle = TEXT("解析を準備中");
		if (RunPrepare())
		{
			CompleteProgress();
		}
		else
		{
			JobPhase = EJobPhase::Idle;
		}
		return FReply::Handled();
	}

	FReply OnStepProcess()
	{
		if (!IsBusy())
		{
			bChainAll = false;
			StartProcessAsync();
		}
		return FReply::Handled();
	}

	FReply OnRunAll()
	{
		StartIngestAsync(true);
		return FReply::Handled();
	}

	FReply OnSyncBrowser()
	{
		if (GEditor && LastAnimSeq.IsValid())
		{
			TArray<UObject*> Objs;
			Objs.Add(LastAnimSeq.Get());
			GEditor->SyncBrowserToObjects(Objs);
		}
		return FReply::Handled();
	}

	FReply OnOpenAsset()
	{
		if (GEditor && LastAnimSeq.IsValid())
		{
			if (UAssetEditorSubsystem* Sub = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
			{
				Sub->OpenEditorForAsset(LastAnimSeq.Get());
			}
		}
		return FReply::Handled();
	}
};

void PopulateSubMenu(UToolMenu* SubMenu)
{
	FToolMenuSection& Section = SubMenu->AddSection(TEXT("MetaHumanMocapSection"), LOCTEXT("MenuSection", "MetaHuman-Mocap"));
	Section.AddMenuEntry(
		TEXT("MetaHumanMocap.Run"),
		LOCTEXT("RunMocap", "実行"),
		LOCTEXT("RunMocapTip", "動画の取り込みから MetaHuman Animator によるアニメーション生成までを実行します。"),
		FSlateIcon(),
		FUIAction(FExecuteAction::CreateStatic(&MetaHumanMocapUI::OpenRunWindow)));
	Section.AddMenuEntry(
		TEXT("MetaHumanMocap.Check"),
		LOCTEXT("CheckPlugins", "依存関係"),
		LOCTEXT("CheckPluginsTip", "MetaHuman-Mocap に必要なプラグインの状態を確認・有効化します。"),
		FSlateIcon(),
		FUIAction(FExecuteAction::CreateStatic(&MetaHumanMocapUI::OpenCheckWindow)));
}

static const FName MetaHumanMocapMenuOwner(TEXT("MetaHuman-Mocap"));
static const FName MhmcCheckTabId(TEXT("MetaHumanMocap_CheckTab"));
static const FName MhmcRunTabId(TEXT("MetaHumanMocap_RunTab"));
static FDelegateHandle GStartupCallbackHandle;

static TSharedRef<SDockTab> SpawnCheckTab(const FSpawnTabArgs& Args)
{
	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		.Label(LOCTEXT("CheckTabLabel", "MetaHuman-Mocap (依存関係)"))
		[
			SNew(SMhmcCheckPanel)
		];
}

static TSharedRef<SDockTab> SpawnRunTab(const FSpawnTabArgs& Args)
{
	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		.Label(LOCTEXT("RunTabLabel", "MetaHuman-Mocap"))
		[
			SNew(SMhmcRunPanel)
		];
}

static void RegisterMenuNow()
{
	if (!UToolMenus::IsToolMenuUIEnabled())
	{
		return;
	}
	FToolMenuOwnerScoped OwnerScoped(MetaHumanMocapMenuOwner);
	UToolMenus* Menus = UToolMenus::Get();
	if (!Menus)
	{
		return;
	}
	UToolMenu* ToolsMenu = Menus->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"));
	if (!ToolsMenu)
	{
		return;
	}
	FToolMenuSection& Section = ToolsMenu->FindOrAddSection(TEXT("Tools"));
	FToolMenuEntry SubEntry = FToolMenuEntry::InitSubMenu(
		TEXT("MetaHumanMocapSubMenu"),
		LOCTEXT("SubMenuLabel", "MetaHuman-Mocap"),
		LOCTEXT("SubMenuTip", "MetaHuman-Mocap ツール"),
		FNewToolMenuDelegate::CreateStatic(&PopulateSubMenu));
	SubEntry.InsertPosition = FToolMenuInsert(NAME_None, EToolMenuInsertType::First);
	Section.AddEntry(SubEntry);
	Menus->RefreshAllWidgets();
}
}

namespace MetaHumanMocapUI
{
void RegisterMenu()
{
	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(MhmcCheckTabId, FOnSpawnTab::CreateStatic(&SpawnCheckTab))
		.SetDisplayName(LOCTEXT("CheckTabDisplay", "MetaHuman-Mocap (依存関係)"))
		.SetTooltipText(LOCTEXT("CheckTabTip", "MetaHuman-Mocap 依存プラグインの確認と有効化"))
		.SetMenuType(ETabSpawnerMenuType::Hidden);

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(MhmcRunTabId, FOnSpawnTab::CreateStatic(&SpawnRunTab))
		.SetDisplayName(LOCTEXT("RunTabDisplay", "MetaHuman-Mocap"))
		.SetTooltipText(LOCTEXT("RunTabTip", "動画からアニメーションを生成"))
		.SetMenuType(ETabSpawnerMenuType::Hidden);

	if (UToolMenus::IsToolMenuUIEnabled())
	{
		RegisterMenuNow();
	}
	else
	{
		GStartupCallbackHandle = UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateStatic(&RegisterMenuNow));
	}
}

void UnregisterMenu()
{
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(MhmcCheckTabId);
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(MhmcRunTabId);
	if (GStartupCallbackHandle.IsValid())
	{
		UToolMenus::UnRegisterStartupCallback(GStartupCallbackHandle);
		GStartupCallbackHandle.Reset();
	}
	if (UToolMenus* Menus = UToolMenus::TryGet())
	{
		Menus->UnregisterOwner(MetaHumanMocapMenuOwner);
	}
}

void OpenCheckWindow()
{
	FGlobalTabmanager::Get()->TryInvokeTab(MhmcCheckTabId);
}

void OpenRunWindow()
{
	FGlobalTabmanager::Get()->TryInvokeTab(MhmcRunTabId);
}
}

#undef LOCTEXT_NAMESPACE
