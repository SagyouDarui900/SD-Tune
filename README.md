# SD-Tune

[日本語](README.md) | [English](README.en.md)

入力音声のピッチを検出し、指定したスケールまたは MIDI ノートに合わせて音程を補正する 64-bit VST3 プラグインです。ピッチ補正に加えて、独立した 2 系統のハーモニー生成とフォルマントシフト機能を備えています。

- **フォーマット**: VST3 (64-bit)
- **対応 OS**: Windows 10 / Windows 11 (x64)
- **フレームワーク**: JUCE 8 (C++20)
- **バージョン**: 1.2.0
- **ライセンス**: MIT License（本体ソースコード）。JUCE 8 をリンクした VST3 バイナリの配布には AGPLv3 の条件が適用されます（「ライセンス」を参照）

## 主な機能

- **YIN ピッチ検出と有声音ゲート**
  - サンプルレートに応じて自動デシメーション（`44.1 / 48 kHz`: 1、`88.2 / 96 kHz`: 2、`192 kHz`: 4）を行い、放物線補間およびオクターブ連続性ヒステリシス（`±12 st ± 80 cent`）を適用してピッチを検出します。
  - ホストのバッファサイズに依存しない固定 `2.0 ms` ホップ周期で `65.0 Hz〜1400.0 Hz`（C2〜F6）の範囲を解析します。
  - RMS（Enter `-58.0 dBFS` / Stay `-61.0 dBFS` 以上）、CMNDF（Enter `0.26` / Stay `0.35` 以下）、4 kHz 以上高域エネルギー比（Enter `0.50` / Stay `0.60` 以下）、ZCR（Enter `0.33` / Stay `0.38` 以下）のシュミットトリガ二重閾値により無声音や歯擦音を判定し、非有声音区間ではピッチホールドおよび `3.0 ms` の原音クロスフェード（Tone 2 ミュート）を実行します。無声音判定には 3 ホップ（`6.0 ms`）のハングオーバーを備え、低遅延モードでも過去側 `16 ms` を含む非対称窓で RMS / HF / ZCR を算出します。
- **ターゲット音高の決定とビブラート制御**
  - `To MIDI`（モノフォニック・ラストノート優先）→ `To MIDI + MIDI Chord` → `To Scale`（12 音スイッチ / スケールプリセット）→ `Thru` の優先順位で目標音高を決定します。
  - 無声音が `50 ms` 継続した場合、IIR 状態と EPOCH 追跡を同時にリセットします。
  - `3.5 Hz` の 2 段カスケードローパスフィルタによるビブラート分離（`Nuance`、ソフトクランプ `±0.65 st` および音程跳躍時の抑制付き）、IIR ポルタメント（`Tune Speed`、`0〜150 ms`）、および `Amount` による補正量の調整に対応しています。`To MIDI` モードは MIDI Pitch Bend（`±2.0 st`）にも対応します。
  - `Humanize` は、同じ目標音が続く場合に補正を徐々にゆるめて元の音程へ戻します（時定数 `0.5 s`）。`Note Transition` は、目標音が変わるときに目標音高を `0〜200 ms` かけて滑らかに移動させます。どちらも `0 %` では従来どおりの動作です（下段コントロールデッキの HUMANIZE / NOTE TRANS ノブとホストオートメーションで操作できます）。
  - スケールプリセットは `23` 種（教会旋法、Blues、Harmonic Major を含むスケール `14` 種、コード `7` 種、ユーティリティ `2` 種）です。`LOCK` がオン（既定）の場合、ファクトリープリセットの適用時に現在のキー／スケール（12 音スイッチ）を維持します。オフの場合はプリセットがクロマチックで上書きします。
- **デュアル・ピーク同期 TD-PSOLA エンジン**
  - デシメーション前のネイティブレートで EPOCH を追跡し、高サンプルレート時の時間量子化ジッターを抑えます。
  - 補正後の共通ピッチを基準として、Tone 1 と Tone 2 のそれぞれに独立した Transpose、Fine、Formant Shift、Formant Preserve（`Presv`）、Level、等パワー Pan を適用します（4 点 3 次 Catmull-Rom 補間および正規化 OLA）。
- **レイテンシ補償（PDC）と出力保護**
  - 既定は `16.0 ms` の先読み PDC（`706 / 768 / 1411 / 1536 / 3072` サンプル）をホストへ通知し、Tone 1、Tone 2、Bypass の位相・時間を同期します。ヘッダー2段目の `LAT` ボタンで `8.0 ms` / `4.0 ms` の低遅延モードに切り替えできます（オートメーション対象外）。切り替え時は DSP が再初期化され、ホストが新しい遅延量で補償し直します。低遅延モードでは PSOLA の安全読込幅と EPOCH 探索範囲が狭くなるため、`8.0 ms` では約 `126 Hz` 未満、`4.0 ms` では約 `255 Hz` 未満の低い音で PSOLA の音質が低下する場合があります。
  - ホストのバイパス時も `processBlockBypassed()` が入力を現在の遅延量だけ遅らせて出力し、遅延量を維持します。バイパス中はピッチ検出、PSOLA、リミッターは実行しません。
  - `Calib` は `5.0 ms`、`Tone 1` / `Tone 2` の `Trans` は `3.0 ms` で平滑化されるため、急なオートメーションやプリセット切替でクリックノイズが出にくくなっています。平滑化中は音程が旧値から新値へ数 ms かけて移動します（真のクロスフェードではなく短時間ランプによる平滑化です）。
  - 出力段にゼロレイテンシの 2 段安全保護リミッター（`-0.3 dBFS` ソフトニー IIR および `0.0 dBFS` ハードクランプ）を備えています。
- **リアルタイム処理とユーザーインターフェース**
  - `processBlock()` 内で動的メモリ確保を行わないロックフリー実装です（`juce::AbstractFifo` による `8.0 ms` 間隔のパケット転送）。
  - アスペクト比固定（`16:10`）のリサイズに対応し（基準 `960 × 600 px`）、画面は Light / Orange の固定パレットです。テーマ切替はありません。表示フォントは Audiowide と Share Tech Mono です。
  - 自動スクロール対応のミニ鍵盤、`160` 点（`1.28 s`）のピッチ軌跡スコープ、およびデチューンメーター（`-50 cent〜+50 cent`）を表示します。
  - ヘッダの `A` / `B` ボタンで 2 つの設定スロットを比較できます。クリックでスロットを切り替え、右クリックで現在のスロットをもう一方のスロットへコピーします。切り替えはホストへのオートメーション通知を行いません。A/B スロットの内容と有効なスロットはプロジェクト保存時に一緒に保存され、再読み込み時に復元されます。

## 用語説明

- **YIN アルゴリズム**: 音声信号の自己相関関数と差分関数を用いて基本周波数（ピッチ）を推定する手法です。
- **CMNDF (Cumulative Mean Normalized Difference Function)**: YIN アルゴリズム内で計算される累積平均正規化差分関数で、値が小さいほど入力信号の周期性が高い（有声音である）ことを示します。
- **ZCR (Zero-Crossing Rate)**: 一定時間内に音声波形が振幅ゼロの軸を交差する回数です。歯擦音やノイズ成分が多い無声音では値が高くなります。
- **TD-PSOLA (Time-Domain Pitch Synchronous Overlap-Add)**: 音声波形のピッチ周期（EPOCH）に同期して切り出した短時間窓を、目標ピッチの間隔で重ね合わせることで音程やフォルマントを変換する時間領域の信号処理方式です。
- **フォルマント (Formant)**: 声道の共鳴によって生じる周波数スペクトルのピーク特性です。フォルマントを保持（Preserve）すると、音程を変えても元の声質が維持されます。
- **PDC (Plugin Delay Compensation)**: プラグイン内部の先読み処理などで発生する音声の遅延時間を DAW へ通知し、他トラックとの再生タイミングを合わせる機能です。
- **EPOCH**: 音声波形の 1 ピッチ周期の開始位置です。TD-PSOLA ではこの位置に同期して波形を切り出します。
- **A/B スロット**: 2 つのパラメータ設定を保持する領域です。A と B を切り替えて設定を比較できます。

## 操作方法

1. 上部の `SCALE PRESET` ボタンまたは 12 音の音名スイッチで、補正先として許可するスケール音を指定します。MIDI ノートで音程を指定する場合は `To MIDI`（単音）または `MIDI Chord`（和音）を有効にします。
2. `Tune Speed`、`Nuance`、`Amount` で補正の追従速度・ビブラートの保持量・全体の適用量を調整します。
3. `Tone 1` / `Tone 2` セクションで、各ボイスの音量（`Level`）、定位（`Pan`）、音程シフト（`Trans` / `Fine`）、フォルマントシフト（`Shift`）、およびフォルマント保持（`Presv`）を設定します。

### 画面操作

| 操作 | 動作 |
| :--- | :--- |
| ドラッグ・マウスホイール | パラメータ値の変更 |
| ダブルクリック | パラメータを初期値へ戻す |
| `Alt` + クリック / `Shift` + ダブルクリック | 数値のキーボード入力 |
| `Shift` + ドラッグ | ノブの微調整（`1800 px` でフルレンジ） |
| `Ctrl` + クリック | パラメータを初期値へ戻す |
| スコープのドラッグ | レビューモードへ入り、履歴をスクロールする。右ドラッグで古いデータ、左ドラッグで新しいデータへ動く |
| スコープのダブルクリック | レビューモードを解除し、ライブ表示へ戻る |
| スコープ右上の `REVIEW` バッジのクリック | レビューモードを解除し、ライブ表示へ戻る |
| ヘッダの `A` / `B` ボタン（クリック） | A/B スロットの切り替え |
| ヘッダの `A` / `B` ボタン（右クリック） | 現在のスロットをもう一方のスロットへコピー |
| ウィンドウ右下隅のドラッグ | アスペクト比（`16:10`）を保持したリサイズ |

## パラメータ一覧

すべてのパラメータは DAW のオートメーションおよびプロジェクト保存に対応しています。

| パラメータ ID | 表示名 | 範囲 / 選択肢 | 初期値 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `tune_speed` | Tune Speed | `0.0 〜 100.0 %` | `85.0 %` | ピッチ補正の追従速度（ポルタメント時間 `0〜150 ms` に対応） |
| `nuance` | Nuance | `0.0 〜 100.0 %` | `80.0 %` | 3.5 Hz 2 段カスケード LPF で抽出したビブラート成分の補正抑制量（ソフトクランプおよび跳躍抑制付き） |
| `amount` | Amount | `0.0 〜 100.0 %` | `100.0 %` | 検出ピッチに対する補正ターゲットの適用比率 |
| `calib` | Calib | `430.0 〜 450.0 Hz` | `440.0 Hz` | 基準音 A4 の周波数 |
| `tune_scale` | To Scale | `Off` / `On` | `On` | 12 音スケール設定へのスナップを有効化 |
| `tune_midi` | To MIDI | `Off` / `On` | `Off` | 入力 MIDI ノート（単音・ラストノート優先）への補正を有効化 |
| `tune_chord` | MIDI Chord | `Off` / `On` | `Off` | 入力中の複数 MIDI ノート（和音）へのスナップを有効化 |
| `scale_c` 〜 `scale_b` | Scale C 〜 B | `Off` / `On` | `On`（全音） | `To Scale` 時に許可する 12 音の各音名スイッチ |
| `master_vol` | Master Vol | `-24.0 〜 +12.0 dB` | `0.0 dB` | 最終出力音量 |
| `byp_level` | Bypass Level | `-60.0 〜 +6.0 dB` | `-60.0 dB` | 未補正原音（Bypass 経路）の出力レベル |
| `byp_pan` | Bypass Pan | `-100.0 〜 +100.0 %` | `0.0 %` | 未補正原音（Bypass 経路）の左右定位 |
| `t1_level` | Tone 1 Level | `-60.0 〜 +6.0 dB` | `0.0 dB` | Tone 1 の出力レベル |
| `t1_pan` | Tone 1 Pan | `-100.0 〜 +100.0 %` | `0.0 %` | Tone 1 の左右定位 |
| `t1_trans` | Tone 1 Trans | `-12 〜 +12 st` | `0 st` | Tone 1 の半音単位トランスポーズ |
| `t1_fine` | Tone 1 Fine | `-100.0 〜 +100.0 cent` | `0.0 cent` | Tone 1 のセント単位微調整 |
| `t1_shift` | Tone 1 Shift | `-12.0 〜 +12.0 st` | `0.0 st` | Tone 1 のフォルマントシフト量 |
| `t1_presv` | Tone 1 Presv | `Off` / `On` | `On` | Tone 1 のフォルマント保持の有効化 |
| `t2_level` | Tone 2 Level | `-60.0 〜 +6.0 dB` | `-60.0 dB` | Tone 2 の出力レベル |
| `t2_pan` | Tone 2 Pan | `-100.0 〜 +100.0 %` | `0.0 %` | Tone 2 の左右定位 |
| `t2_trans` | Tone 2 Trans | `-12 〜 +12 st` | `0 st` | Tone 2 の半音単位トランスポーズ |
| `t2_fine` | Tone 2 Fine | `-100.0 〜 +100.0 cent` | `0.0 cent` | Tone 2 のセント単位微調整 |
| `t2_shift` | Tone 2 Shift | `-12.0 〜 +12.0 st` | `0.0 st` | Tone 2 のフォルマントシフト量 |
| `t2_presv` | Tone 2 Presv | `Off` / `On` | `On` | Tone 2 のフォルマント保持の有効化 |
| `t1_diatonic` | Tone 1 Diatonic | `Off` / `On` | `Off` | Tone 1 の `Trans` を現在のスケール上の度数シフトとして適用する |
| `t2_diatonic` | Tone 2 Diatonic | `Off` / `On` | `Off` | Tone 2 の `Trans` を現在のスケール上の度数シフトとして適用する |
| `scale_lock` | Scale Lock | `Off` / `On` | `On` | ファクトリープリセットの適用時に現在のキー／スケール（12 音スイッチ）を維持する。オフの場合はプリセットがクロマチックで上書きする |
| `humanize` | Humanize | `0.0 〜 100.0 %` | `0.0 %` | 同じ目標音が続く場合に補正を徐々にゆるめて元の音程へ戻す（時定数 `0.5 s`）。`0 %` では従来どおりの動作。下段コントロールデッキの HUMANIZE ノブで操作できる |
| `note_trans` | Note Transition | `0.0 〜 100.0 %` | `0.0 %` | 目標音が変わるときに目標音高を `0〜200 ms` かけて滑らかに移動させる。`0 %` では従来どおりの動作。下段コントロールデッキの NOTE TRANS ノブで操作できる |
| `latency_mode` | Latency Mode | `16 ms` / `8 ms` / `4 ms` | `16 ms` | 遅延モード。切り替え時は DSP が再初期化され、ホストが新しい遅延量で補償し直す。ヘッダー2段目の `LAT` ボタンでも切り替えできる |

## プリセット一覧

| # | プリセット名 | 設定概要 |
| :---: | :--- | :--- |
| 1 | `INIT` | クロマティック補正の標準設定（`Speed 85%`, `Nuance 80%`, `Amount 100%`） |
| 2 | `KEROVEE HARD` | 追従速度とニュアンス抑圧を最大にした階段状ピッチ補正（`Speed 100%`, `Nuance 100%`） |
| 3 | `NATURAL VOCAL` | ビブラートを残す補正設定（`Speed 45%`, `Nuance 30%`, `Amount 85%`, `Humanize 20%`, `Note Trans 15%`） |
| 4 | `OCTAVE DOUBLE` | Tone 1 の本体に Tone 2 の `-12 st` フォルマント保持オクターブ音（`-6.0 dB`, `Humanize 10%`, `Note Trans 10%`）を重ねる設定 |
| 5 | `3RD HARMONY` | Tone 1（`Pan -20%`）に Tone 2 の `+4 st` 長 3 度ハーモニー（`Level -4.5 dB`, `Pan +20%`, `Shift +1.5 st`, `Humanize 10%`, `Note Trans 10%`）を加える設定 |
| 6 | `FORMANT SHIFT` | `+5 st` のピッチシフトと `Presv OFF` によるフォルマント連動の音色変換設定 |

## インストールとビルド

### インストール

#### インストーラー版（推奨）

1. GitHub の Releases ページから `SD-Tune-v1.2.0-win64-setup.exe` をダウンロードして実行します。
2. インストーラーが `SD-Tune.vst3` を次のディレクトリに配置します。
   ```text
   C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3
   ```
   Windows SmartScreen の警告が表示された場合は、「詳細情報」を選択してから「実行」を選択します。
3. DAW を起動し、VST3 プラグインの再スキャンを実行します。

#### ZIP 版（手動配置）

1. GitHub の Releases ページから `SD-Tune-v1.2.0-win64-vst3.zip` をダウンロードします。
2. zip を展開し、`SD-Tune.vst3` フォルダを次のディレクトリに配置します。
   ```text
   C:\Program Files\Common Files\VST3\SD-Tune.vst3
   ```
   `SD-Audio` サブフォルダ（`C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3`）へ配置してもかまいません。
3. DAW を起動し、VST3 プラグインの再スキャンを実行します。

### ビルド手順（Windows x64）

必要環境: Windows 10 / 11 (x64)、CMake 3.22 以上、Visual Studio 2022（C++ デスクトップ開発ワークロード）

```powershell
# 1. サブモジュール（JUCE）を含めてクローン
git clone --recurse-submodules https://github.com/SagyouDarui900/SD-Tune.git
cd SD-Tune

# 2. CMake 構成
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Release ビルド
cmake --build build --config Release -- /nr:false /m:1
```

> `/nr:false /m:1` は Visual Studio 2022 Build Tools 環境での MSBuild ノード再利用による待機状態を回避するためのオプションです。

ビルド成果物は `build/SDTune_artefacts/Release/VST3/SD-Tune.vst3` に出力されます。

### テスト

```powershell
ctest --test-dir build -C Release --output-on-failure
```

- `PitchDetectorTest`: YIN ピッチ検出および有声音ゲートの単体テスト
- `PsolaVoiceTest`: TD-PSOLA ボイスのピッチ・フォルマント変換テスト
- `TargetResolverTest`: ターゲット音高優先順位チェーンのテスト
- `StrictParseTest`: 数値文字列の厳密パース処理の単体テスト
- `IntegrationTest`: プロセッサ全体のエンドツーエンド統合テスト

### CI

GitHub Actions は `main` への push と pull request でビルドとテストを実行します。タグ `v*` の push では Windows ビルドとテストを実行し、Release を作成します。ワークフローは `.github/workflows/ci.yml` と `.github/workflows/release.yml` です。

## 仕様上の補足

### ディレクトリ構成

```text
SD-Tune/
├── CMakeLists.txt
├── LICENSE
├── Resources/
│   └── Fonts/               # Audiowide、Share Tech Mono フォント (SIL OFL 1.1)
├── Source/
│   ├── PluginEditor.*       # GUI エディタ
│   ├── PluginProcessor.*    # オーディオプロセッサ・APVTS・FIFO
│   ├── StrictParse.h        # ロケール非依存の厳密な数値パース
│   ├── dsp/
│   │   ├── DcBlocker.h
│   │   ├── FactoryPresets.h
│   │   ├── PitchDetector.h
│   │   ├── PsolaVoice.h
│   │   ├── SafetyLimiter.h
│   │   ├── ScalePresets.h
│   │   └── TargetResolver.h
│   └── ui/
│       ├── PitchVisualizer.h
│       ├── RetroLookAndFeel.h
│       └── SDCommonUI.h
├── Tests/
│   ├── IntegrationTest.cpp
│   ├── PitchDetectorTest.cpp
│   ├── PsolaVoiceTest.cpp
│   ├── StrictParseTest.cpp
│   └── TargetResolverTest.cpp
├── .github/
│   └── workflows/
│       ├── ci.yml
│       └── release.yml
├── installer/
│   └── SD-Tune.iss          # Windows インストーラー (Inno Setup)
└── JUCE/                    # git サブモジュール (JUCE 8)
```

## 注意事項

- v1.1.0 からキー／スケールロック（`LOCK`、既定オン）が追加されました。オンのときファクトリープリセットの適用で 12 音スイッチが維持されます。従来はクロマチックで上書きされていました。
- v1.1.0 からメーカーコードが `Sdau` から `SgDr` に変わりました。既存のプロジェクトではプラグインの再認識が必要になる場合があります。
- 本プラグインは生成 AI のサポートを受けて作成されました。個別の環境依存の不具合や機能追加要望には対応できない場合があります。不具合修正等のプルリクエストは受け付けています。
- 本ソフトウェアの使用によって生じた損害や障害について、作成者は責任を負いません。

## ライセンス

- **本体ソースコード**: MIT License（[LICENSE](LICENSE)、Copyright (c) 2026 🈂️行）
- **組み込みフォント**: SIL Open Font License 1.1（`Resources/Fonts/Audiowide-OFL.txt`、`Resources/Fonts/ShareTechMono-OFL.txt`）
- **JUCE 8**: [JUCE ライセンス条項](https://juce.com/juce-8-licence/) に準拠します。JUCE 8 は AGPLv3 / 商用ライセンスの二択です。JUCE 8 をリンクした VST3 バイナリの配布には AGPLv3 の条件が適用されます（現行は AGPLv3 のまま配布します）。

この節はライセンス表記の整理であり、法的な助言ではありません。各条項の原文を参照してください。
