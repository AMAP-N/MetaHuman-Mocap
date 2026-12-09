[English](README.md) | [日本語](README_ja.md)

# MetaHuman-Mocap

Standalone Unreal Engine 5.8 Editor plugin for ingesting video files and running MetaHuman Animator markerless motion capture to export animation sequences (`AnimSequence`).

## Overview

`MetaHuman-Mocap` provides a self-contained Slate workflow in Unreal Engine 5.8 that decodes `.mp4` / `.mov` video into original-resolution PNG image sequences and WAV audio, prepares MetaHuman Capture Data and `UMetaHumanPerformance` assets, executes offline processing asynchronously, and exports skeletal animations onto a target preview skeletal mesh.

## Requirements

### System

- Unreal Engine 5.8 (Windows 64-bit, Launcher build)
- Windows 10 / 11 64-bit

### Required Unreal Engine Plugins

Checked and managed from `Tools -> MetaHuman-Mocap -> 依存関係`:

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
- `ElectraCodecs` / `AV1DecoderElectra` / `VPxDecoderElectra` / `OpusDecoderElectra` / `EditorScriptingUtilities` (enabled by `.uplugin`)

## Features

- Main menu integration at `Tools -> MetaHuman-Mocap` (`実行` and `依存関係`)
- Drag-and-drop video loading (`.mp4`, `.mov`) and image sequence directory input
- Original-resolution frame extraction with no downscaling and optional start/end time range
- Asynchronous MetaHuman Animator processing with real-time progress bar and cancel support
- Hardware telemetry (CPU logical threads, physical RAM, process RAM, commit memory, GPU VRAM)
- Configurable OS-level resource caps (CPU thread affinity, physical RAM working-set cap, and `r.Streaming.PoolSize` VRAM cap), defaulting to 70% of detected machine capacity
- Stage-boundary garbage collection and memory trim between offline tracking stages

## Installation

1. Copy `Plugins/MetaHuman-Mocap` into your Unreal Engine 5.8 project's `Plugins/` directory:

```text
YourProject/
  YourProject.uproject
  Plugins/
    MetaHuman-Mocap/
      MetaHuman-Mocap.uplugin
      Binaries/
      Source/
```

Prebuilt Win64 Editor binaries (`BuildId: 55116800`) and full C++ source code are included.

2. Launch the project in Unreal Engine 5.8.
3. Open `Tools -> MetaHuman-Mocap -> 依存関係` to check required engine plugins and enable any disabled plugins if prompted.
4. Open `Tools -> MetaHuman-Mocap -> 実行`, drop or select a video file, configure output folder and resource limits, and run animation generation.

## Disclaimer

This plugin is not affiliated with or endorsed by Epic Games. Use this software at your own risk; the authors assume no liability for any damage or data loss resulting from its use.

## License

[MIT License](LICENSE)
