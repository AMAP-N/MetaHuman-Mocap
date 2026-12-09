[English](README.md) | [日本語](README_ja.md)

# MetaHuman-Mocap

Unreal Engine 5.8 向けのスタンドアロン エディタプラグインです。動画ファイルの取り込みから MetaHuman Animator によるアニメーションシーケンス（`AnimSequence`）生成までを一貫して行えます。

## 概要

`MetaHuman-Mocap` は、`.mp4` / `.mov` 動画から元解像度のまま PNG 連番画像および WAV 音声を抽出し、Capture Data と `UMetaHumanPerformance` アセットを構築して非同期解析を行い、指定したターゲットメッシュ向けのアニメーションを書き出す Slate ベースのツールです。

## 動作要件

### システム

- Unreal Engine 5.8（Windows 64-bit ランチャー版）
- Windows 10 / 11 64-bit

### 必要な Unreal Engine プラグイン

`Tools -> MetaHuman-Mocap -> 依存関係` 画面から状態確認と有効化を行えます。

- `MetaHumanBodyTracker`
- `MetaHuman`
- `MetaHumanCoreTech`
- `NNERuntimeORT`
- `RigLogic`
- `IKRig`
- `CaptureData`
- `CaptureManagerEditor`
- `PerformanceCaptureCore`
- `ImgMedia`
- `ElectraCodecs` / `AV1DecoderElectra` / `VPxDecoderElectra` / `OpusDecoderElectra` / `EditorScriptingUtilities`（`.uplugin` で有効化）

## 主な機能

- メインメニュー `Tools -> MetaHuman-Mocap`（`実行` / `依存関係`）への統合
- `.mp4` / `.mov` 動画のドラッグ&ドロップ読み込みおよび連番画像ディレクトリの指定に対応
- 入力解像度を縮小しない元解像度フレーム抽出と開始/終了秒の範囲指定
- 進捗バー表示と中断ボタンを備えた非同期解析・書き出し処理
- CPU 論理スレッド数、物理 RAM、プロセス RAM、コミットメモリ、GPU VRAM の実測表示
- 機種の最大値の 70% を初期値とする OS レベルの CPU スレッド・物理 RAM・VRAM 上限設定
- ステージ切り替え時のガベージコレクションとメモリ解放

## インストールと使い方

1. リポジトリ内の `Plugins/MetaHuman-Mocap` を、お使いの Unreal Engine 5.8 プロジェクトの `Plugins/` フォルダへコピーします。

```text
YourProject/
  YourProject.uproject
  Plugins/
    MetaHuman-Mocap/
      MetaHuman-Mocap.uplugin
      Binaries/
      Source/
```

Win64 エディタ用ビルド済みバイナリ（`BuildId: 55116800`）および C++ ソースコード一式を含みます。

2. Unreal Engine 5.8 でプロジェクトを起動します。
3. `Tools -> MetaHuman-Mocap -> 依存関係` を開き、必要なプラグインが有効になっているか確認します。
4. `Tools -> MetaHuman-Mocap -> 実行` を開き、動画ファイルをドロップまたは指定してアニメーション生成を実行します。

## 免責事項

本プラグインは Epic Games, Inc. とは一切関係ありません。本ソフトウェアの利用によって生じたいかなる損害についても、作者は一切の責任を負いません。

## ライセンス

[MIT License](LICENSE)
