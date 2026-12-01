# SD-Tune — ピッチ補正 & デュアルハーモニー VST3

[English](README.md) | [日本語](README.ja.md)

SD-Tune は、**C++20** と **JUCE 8** で実装した 64-bit **VST3** ピッチ補正・デュアルハーモニープラグインです。  
名作フリーVST「KeroVee」の直感的なワークフロー（12音スケールスナップ・MIDI絶対/コード追従・デュアルボイスフォルマントシフト）と SD-Series 共通の 2000年代 Flash / BMS BGA 風ハイコントラスト UI を組み合わせ、ストリーミング DSP による低ジッター・透明感の高いピッチ/フォルマント処理を提供します。

---

## 主な機能

- **高精度 YIN ピッチ検出 & 3指標有声音ゲート**
  - 高サンプルレート自動デシメーション（`44.1/48 kHz: D=1`, `88.2/96 kHz: D=2`, `192 kHz: D=4`）、放物線補間、オクターブ連続性ヒステリシス（±12 st ± 80 cent）を搭載。
  - ホストバッファサイズに依存しない厳密な `2.0 ms` ホップ周期（`65.0 Hz〜1400.0 Hz` / C2〜F6）。
  - RMS（≥ −58.0 dBFS）・CMNDF（≤ 0.30）・4 kHz+ 高域エネルギー比（≤ 0.55）・ZCR（≤ 0.35）の3指標で歯擦音/息漏れを検知し、ピッチホールド + 3.0 ms 原音クロスフェード（Tone 2 ミュート）を実行。

- **ターゲット音高決定 & 非干渉型ビブラート制御**
  - 優先順位チェーン: `To MIDI`（モノフォニック・ラストノート優先）→ `To MIDI + MIDI Chord` → `To Scale`（12音スイッチ / Scale Preset メニュー）→ `Thru`。
  - `PluginProcessor` 一元管理の 50 ms 無声音リセットで IIR 状態と EPOCH 追跡を同時リセット → フレーズ冒頭ベンドを防ぎ短子音後の位相連続性を保持。
  - 6.0 Hz 1次 LPF ビブラート分離（Nuance）・Tune Speed IIR ポルタメント（0〜150 ms）・Amount ブレンド。

- **デュアル・ピーク同期 TD-PSOLA エンジン**
  - デシメーション前ネイティブレート EPOCH 追跡で高サンプルレート時の時間量子化ジッターを排除。
  - 共通補正音高をベースに Tone 1 / Tone 2 が独立した Transpose / Fine / Formant Shift / Presv / Level / 等パワー Pan を適用（4点3次 Catmull-Rom 補間 + 正規化 OLA）。

- **固定 16.0 ms PDC & 2段安全保護リミッター**
  - 全サンプルレートで固定 16.0 ms 先読み PDC（706 / 768 / 1411 / 1536 / 3072 samples）を通知し、Tone 1 / Tone 2 / Bypass を完全サンプル同期。
  - ゼロレイテンシ 2段保護（−0.3 dBFS ソフトニー IIR + 0.0 dBFS ハードクランプ）を出力段に搭載。

- **リアルタイム安全性 & UI**
  - `processBlock()` 内ゼロアロケーション・ロックフリー実装（`juce::AbstractFifo` による 8.0 ms 間隔 `PitchPacket` 転送・固定長 MIDI 配列）。
  - アスペクト比固定リサイズ対応 `840 × 460 px`、4テーマ切替（Light/Dark × Orange/Cyan）、自動スクロールミニ鍵盤、160点ピッチ軌跡スコープ（1.28 s）、デチューンメーター（−50 c〜+50 c）。

---

## ファクトリープリセット

| # | 名前 | 説明 |
|---|------|------|
| 1 | `INIT` | バランス型クロマティック補正（Speed 85%, Nuance 80%, Amount 100%） |
| 2 | `KEROVEE HARD` | 古典的ハード補正ロボット音声（Speed 100%, Nuance 100%） |
| 3 | `NATURAL VOCAL` | 自然なビブラートを維持する透明感の高い補正（Speed 45%, Nuance 30%, Amount 85%） |
| 4 | `OCTAVE DOUBLE` | Tone 1 本体 + Tone 2 −12 st フォルマント保持オクターブレイヤー（−6.0 dB） |
| 5 | `3RD HARMONY` | パン振り本体（−20%）+ +4 st 長3度ハーモニー（+20%, +1.5 st フォルマントシフト） |
| 6 | `FORMANT SHIFT` | +5 st ピッチ + フォルマントシフト（Presv OFF）で声色変換 |

---

## ビルド・テスト手順（Windows x64）

### 必要環境

| ツール | バージョン |
|--------|-----------|
| OS | Windows 10 / 11 (x64) |
| CMake | 3.22 以上 |
| Visual Studio | 2022（または Build Tools 2022）Desktop C++ ワークロード付き |
| C++ 標準 | C++20 |

### 手順

```powershell
# 1. サブモジュール（JUCE）ごとクローン
git clone --recurse-submodules https://github.com/SagyouDarui900/SD_tune.git
cd SD_tune

# 2. CMake 構成
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Release ビルド
cmake --build build --config Release -- /nr:false /m:1

# 4. テスト実行
ctest --test-dir build -C Release --output-on-failure
```

> **補足:** `/nr:false /m:1` は Visual Studio 2022 Build Tools 環境での MSBuild ノード再利用ハング回避オプションです。

ビルド成果物:
```
build/SDTune_artefacts/Release/VST3/SD-Tune.vst3
```

---

## プロジェクト構成

```
sd-tune-vst3/
├── CMakeLists.txt           # トップレベルビルドスクリプト
├── Source/
│   ├── PluginProcessor.*    # オーディオプロセッサ（APVTS・DSP・PDC・FIFO）
│   ├── PluginEditor.*       # GUI エディタ・リサイズ対応レイアウト
│   ├── dsp/
│   │   ├── PitchDetector.h  # YIN 自己相関ピッチ検出エンジン
│   │   ├── PsolaVoice.h     # ピーク同期 TD-PSOLA ボイス
│   │   ├── TargetResolver.h # ターゲット音高優先順位チェーン
│   │   ├── SafetyLimiter.h  # 2段出力保護
│   │   ├── DcBlocker.h      # 1次 HP DC フィルタ
│   │   ├── FactoryPresets.h # 6種ファクトリープリセット
│   │   └── ScalePresets.h   # スケール/コードプリセット一覧
│   └── ui/
│       ├── PitchVisualizer.h   # ミニ鍵盤・ピッチスコープ・デチューンメーター
│       └── RetroLookAndFeel.h  # Y2K ベクターLookAndFeel（4テーマ）
├── Tests/
│   ├── PitchDetectorTest.cpp
│   ├── PsolaVoiceTest.cpp
│   ├── TargetResolverTest.cpp
│   └── IntegrationTest.cpp     # 6グループ エンドツーエンドテスト
├── Resources/
│   └── Fonts/               # 組み込み OFL フォント
├── JUCE/                    # git サブモジュール（JUCE 8）
├── LICENSE                  # MIT
└── .github/
    └── workflows/
        └── ci.yml
```

---

## ライセンス

- **本体ソースコード:** MIT License — [LICENSE](LICENSE) 参照
- **組み込みフォント**（`Encode Sans Expanded`, `Chakra Petch`）: SIL Open Font License 1.1 — `Resources/Fonts/OFL.txt` / `Resources/Fonts/ChakraPetch-OFL.txt` 参照
- **JUCE 8:** [JUCE ライセンス条件](https://juce.com/juce-8-licence/) に準拠
