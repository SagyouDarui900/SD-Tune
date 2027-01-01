# Changelog

## v1.2.0 (2027-01-01)

機能面コードレビュー対応、ダイアトニックハーモニー / MIDI Pitch Bend 追加、UI 修正。

- `TargetResolver.h`: ビブラート差分 `deltaVib` に `±0.65 st` の `tanh` ソフトクランプ、音程跳躍直後の `25 ms` フェードイン、追従距離ゲート（`0.75〜1.50 st`）を追加しオーバーシュートを抑制。`Humanize` ホールドリセットにヒステリシス（`0.65 st`）と最小滞在時間（`20 ms`）を追加。
- `PsolaVoice.h`: `EpochTracker::findPeakInWindow()` に前回位置付近を優先する距離重み付けを追加。下方向シフトかつフォルマント非保持（`alphaFmt < 1.0 && Tout > T0`）時にグレイン半窓長 `H` を `min(Tout, T0 / alphaFmt)` まで拡張。
- `PitchDetector.h`: RMS / HF / ZCR 計算窓を過去側 `16 ms` を含む非対称窓へ変更し、低遅延モード（`4 ms` / `8 ms`）での低音域解析窓を確保。無声音遷移に 3 ホップ（`6.0 ms`）のハングオーバーを追加。
- ダイアトニックハーモニーモード `t1_diatonic` / `t2_diatonic`（`DIAT` トグル）を追加（計 40 パラメータ）。
- `To MIDI` / `MIDI Chord` モードで MIDI Pitch Wheel（`±2.0 st`）に対応。
- `latency_mode` を非オートメーション化（`withAutomatable(false)`）。`toggleAB()` で `updateHostDisplay(withProgramChanged)` を呼ぶよう改善。
- UI 修正: ノブ名および `CALIB` 数値の白文字不具合を修正、黒鍵の Z オーダーを白鍵より前面に修正、Tone 1/2 ミュート時の `DIAT` 減光連動、自動 `REVIEW` 突入を再生停止エッジのみに変更、`scale_lock` / `latency_mode` をプリセットハイライト解除対象から除外、ヘッダー右端にバージョン番号を埋め込み（`v1.2.0 // YIN + PSOLA`）。
- `README.md` / `README.en.md` を現行仕様へ同期。

## v1.1.3 (2026-12-30)

品質向上・完成度アップ修正指示書（v1.1.2 → 次期バージョン向け）の全件修正。音質・ピッチ追従・実用性の改善。

- グレイン端のハードクランプをソフトテーパー化（`PsolaVoice.h`）。低域・大きなフォルマントシフト時、特に 4 ms モードでのグレイン端の折れ点（バズ・金属的ノイズ）を低減する。最大スルーレートは旧 0.0460519 に対し新 0.0463361（+0.6%）で、信号自身の傾きに支配されるためキンクの指標は二階差分に置き換えた（二階差分は旧比 −40%）。T-1 条件（4 ms / 110 Hz / +12 st フォルマント）では出力レベルが −1.23 dB 低下する。聴感確認は未実施。
- 下方向シフト時の OLA 正規化フロアを 1.0f から 0.45f へ変更。`Tout > T0`（オクターブ下や低域ハーモニー）での谷間の凹みを持ち上げ、トレモロ感・音の痩せを低減する。出力レベルは上がる（220 Hz → −12 st で RMS −12.51 → −9.89 dBFS、+2.62 dB）。聴感確認は未実施。
- `TargetResolver` のビブラート分離を 1 次・6.0 Hz LPF から 2 段カスケード（fc 約 3.5 Hz）へ変更。`Nuance` ノブのコントラストが明確になる。`Nuance = 0%` ではビブラート振幅が入力を約 15% 上回る（5.5 Hz・±50 cent で 0.578 st）。聴感確認は未実施。
- 有声／無声判定にヒステリシス（シュミットトリガ）を導入。Enter は RMS −58 dB / CMNDF 0.26 / HF 比 0.50 / ZCR 0.33、Stay は RMS −61 dB / CMNDF 0.35 / HF 比 0.60 / ZCR 0.38。語尾・子音境界での `voiced` チャタリングと `voicedBlend` のフラッターを抑制する。早期無声終了の RMS しきい値も前フレームの有声状態に連動する（有声 −61 dB / 無声 −58 dB）。
- `f0Hz` に 3 フレーム（6 ms）メディアンフィルタを追加。1 フレームだけの誤検出スパイクを除去する。実際の音程ステップは 1 フレーム遅れて追従する。
- MIDI サステインペダル（CC 64）に対応。`To MIDI` / `MIDI Chord` 使用時にペダルを踏んでいる間は離鍵してもターゲットノート／コードを保持し、ペダルを離すと解除する。All Notes Off / All Sound Off ではペダル状態もクリアする。`latency_mode` 切替時と `resetAllDsp()` でもペダル状態を扱う。
- ファクトリープリセットに `humanize` / `noteTrans` を反映。`NATURAL VOCAL` は humanize 20% / noteTrans 15%、`OCTAVE DOUBLE` と `3RD HARMONY` は 10% / 10% になった（`INIT`・`KEROVEE HARD`・`FORMANT SHIFT` は 0% のまま）。
- `latencyButton` のツールチップに 4 ms モードの低域限界を明示（約 255 Hz 未満でエポック探索幅が狭くなる旨）。
- A/B スロットでプリセット番号を保持するよう修正。`toggleAB()` / `copyCurrentToOtherAB()` でプログラム番号も入れ替え／コピーし、状態保存に `abOtherProgram` を追加した（旧ステートとの互換性あり）。
- `latency_mode` 変更検出に重複抑止ガードを追加（`processBlock()` と `processBlockBypassed()` の両方）。連続した切替のトリガーを減らす整理で、JUCE の `AsyncUpdater` による合流は従来どおり。
- 正規化分母をテーパー前 Hann 重み和（`normWeightRing`）に分離し、テーパーの落ち込みが最大 `1/フロア` 倍まで持ち上げられてキンクが増幅されるのを防いだ。死んだ `weightRing` を削除した（内部整理）。
- テストを追加：境界テーパー（T-1、二階差分による判別）、下方向シフト振幅リップル（T-2）、ビブラート分離（T-3、絶対振幅による判別）、ゲートヒステリシス（T-4、実稼働経路を含む）、3 点メディアン（T-5）、MIDI CC 64 サステイン（T-6）、プリセット反映（T-7）、A/B プログラム入替。既存テスト `testFactoryPresetHumanizeDefaults()` / `testFactoryPresetResetsHumanizeNoteTrans()` の期待値を新プリセット値に更新した。`runTwoVoices` の周波数計測を YIN から自己相関ピークへ変更した（テストハーネスの計測器の問題で、プラグイン出力の音程誤りではない）。

## v1.1.2 (2026-12-25)

深掘りコードレビューに基づく修正と最適化。

- `StrictParse.h` の `std::strtod` をロケール非依存の `std::from_chars`（`<charconv>`）へ置換（先頭の単一 `'+'` にも対応し、厳密検証を維持）。
- `sanitizeSlotStateTree()` でネストした `ABSlotOther` / `schemaVersion` / `abActiveSlot` の除去、重複 `PARAM` の削除、`sdtune::tryParseDouble` による厳密パースと範囲クランプ／スナップを追加。`setStateInformation()` の `ABSlotOther` 除去を `while` ループに変更。
- `humanize` / `note_trans` に 5 ms の `SmoothedValue` を追加し、`processBlock()` でサンプル単位の平滑化へ移行（古いコメントも更新）。
- `handleAsyncUpdate()` での `latency_mode` 切替時に保持中の MIDI ノート・コード状態を退避／復元するよう修正。
- `toggleAB()` でライブの `latency_mode` を保持して A/B 切替時の不要な再初期化・PDC 変動を防止。
- `processBlockBypassed()` に `targetResolver.reset()` を追加。
- `applyFactoryPreset()` と `applyScalePresetTransaction()` のホスト向けジェスチャ通知をまとめて囲むよう整理。
- `PitchDetector.h` のオクターブ連続性ヒステリシス重複処理をローカルラムダ `tryOctaveCandidate` へ共通化。
- `PitchVisualizer.h` の `setScaleMask()` に変更なしの早期リターン、`paint()` に `safeTileH = std::max(1, tileHeightPx)` ガードを追加。
- `PluginEditor.cpp` にプリセット適用時の `presetToggleDirty` クリア、`setBypassState` の変更なし早期リターン、`timerCallback()` での `abBtn` 表示同期を追加。
- `prepareToPlay()` 後の二重ゼロクリア（約 1.87 MB）を `resetAllDsp(false)` により解消。
- `TargetResolver.h` で `Thru` モード中にピッチ移動で Humanize ホールドタイマーが不要にリセットされないよう修正。
- `README.md` / `README.en.md` に `StrictParse.h` / `StrictParseTest.cpp` の記述を追加。

## v1.1.1 (2026-12-24)

2026-12-23 の総合コードレビュー（33 件）に対する修正。未リリース。

- レイテンシモードの切替をメッセージスレッドへ移した（`AsyncUpdater` 経由。`processBlock` は保留中のモードだけを記録し、`handleAsyncUpdate` で `suspendProcessing` を挟んで `prepareToPlay` を呼ぶ。連続した切替は最新のモードだけが適用される）。`getLatencySamples()` は `processBlock` 内では変わらなくなる。
- 全出力ミュートの立ち上がりで最後の有声結果を消去し（P0-2 (a)）、最初のスキップサンプルで旧グレインの残存区間 `[nRef, nRef + 2*hMax]` を `weightRing` 込みでクリアし（P0-2 (b)）、`updateEpochs()` 内で EPOCH チェーンの再シード条件を `getLatestEpoch() < nRef - 2*cachedStepHi` とした（P0-2 (c)）。
- ノブの数値入力を厳密なパーサーに置き換えた（`tryParseDouble`／`tryParseDoubleWithSuffix`。不正入力は現在値を維持する。`parseDb`／`parsePan`／`parseStandardUnitValue` の 10 系統（`master_vol` を含む）と `CalibControl::applyLabelText()` に適用した。HUMANIZE／NOTE TRANS の「%」接尾辞の受け付けも含む）。`"-3.5dB"`（スペースなし）や `"L 12"` も受け付けられる（計画書の文言よりやや広い。確認の対象）。
- `Tone 2 Level` ノブのミュート時グレーアウトを解除した（`setBypassState` を `false` に統一。Tone 1／BYP LVL と同じ扱い）。
- エディタメンバに `juce::TooltipWindow` を追加した（`setTooltip()` の呼び出しはあったが生成がなかった）。
- `CalibControl` を差分ドラッグ化した（縦方向のみ。Alt／Ctrl／ポップアップのガード、ホイール 0.1 Hz・Shift 時 0.01 Hz、右クリックメニュー）。ダブルクリックの割り当てを逆にした（通常＝440.0 Hz へリセット、Shift＋ダブルクリック＝入力を開く。挙動変更）。
- ファクトリープリセット 6 個すべてに `humanize`／`note_trans` を 0.0f で追加し、プリセット適用で両方が 0% へ戻るようにした。
- レイテンシ／サンプルレートをアトミック化し、状態読み込み時の修復を `sanitizeSlotStateTree()` へ統一した（`replaceState()` の前に修復し、読み込み時のホスト通知をなくした）。
- `hpf50` だけを `BiquadD`（倍精度）化した（予防的な変更。検証で実測した偏差は最大 0.02 dB）。Note Transition のグライド係数をキャッシュし、Humanize の指数計算を漸化式に置き換えた（0% からの持ち上げ時も旧式と一致するよう、漸化式の更新は `humanizeRatio > 0.0` の条件の外へ出した。比較テスト `testHumanizeRecurrenceMatchesDirectExp` で 1.2M サンプル（常時 100% と 0% からの持ち上げ）を旧式（直接 exp）と比べ、全サンプルが float レベルで一致した。double での最大差分 3.8e-6 は `mCorrected` の float 化によるもの）。ホールドタイマーは 10 秒上限付きの飽和加算とした（192 kHz で約 3.1 時間のオーバーフローがなくなる）。
- スコープの黒鍵レーンに shading の上にガイド帯を重ねて描くようにした。ホスト再生中は REVIEW へ自動突入しなくなった（playhead を取得できないホストでは再生中とみなすため自動突入しない。手動のドラッグ突入は可能）。スコープのスクロール感度を 1 px＝1 px にし、方向を反転した（右ドラッグで古いデータ。`kScopeDragDirection` で切り替えられる。設計判断のため実機確認で方向を確認する）。デチューン表示を ±50c でクランプした（バーと数値が一致する。真値は表示されなくなる）。TARGET NOTE の整数丸めは存在しなかったため対象外（新ヘッダーでは TARGET 表示は音名のみとし、Hz 値は CALIB コントロールで表示する）。
- 標準ボタンにホバー・押下フィードバックを付けた。`RetroSlider::mouseUp()` のドラッグ終了漏れを修正した（左ドラッグ中に右ボタンを押したまま左を離す場合にだけ起きる）。
- リミッターの GR を `getLimiterGrDb()` で公開し、ヘッダー 2 段目に LIM インジケータを追加した（GR が 0.01 dB を超えると点灯。バイパス時は 0 dB にリセットされる）。
- `PitchVisualizer` を `setOpaque(true)` 化し、早期 return の前に背景を塗るようにした。ロックマーカーの円を約 5.4 px 左へ移動し、デチューン列へのはみ出しをなくした。
- `JUCE_DISPLAY_SPLASH_SCREEN=0` を `CMakeLists.txt` から除去した（JUCE 8 では不要なだけでなくコンパイラ警告になる）。
- UI をリデザインした（左サイドバーを廃止し、2 段ヘッダー化。スコープ 688 px→852 px。デッキは 240 px×4 列。HUMANIZE／NOTE TRANS ノブを画面に追加した。1. SCALE & TUNE TO パネルは一体型鍵盤、面取り角の統一、オレンジ全面塗りの削減（14/17→2/17）、PRESET／LOCK と MIDI／CHORD の境界整合、MIDI–CHORD 接続線。仕様タグは 2 段目ヘッダーへ移設し、「PITCH & HARMONY」の副題行はなくなった）。
- `Source/ui/SDCommonUI.h` を正本と同期した（共通欠陥 2 件：バイポーラ中心マーカーのはみ出し、`kKnobLitThreshold` の単位混用。md5 一致を確認済み）。
- README（日本語版・英語版）を更新した（パラメータ表に 4 行追加。総数は 38 個。低遅延モードの説明を PSOLA 安全読込幅と EPOCH 探索窓の崩壊（両方とも同じ 255.3 Hz 閾値）に訂正。ディレクトリ構成に `SDCommonUI.h` を追加。操作表に 5 行追加。HUMANIZE／NOTE TRANS の記述をデッキのノブに合わせた。`LAT` ボタンの位置記述を「ヘッダー 2 段目」に直した）。
- 回帰テストを追加した（`testMutedGrainTailCleared`、`testStaleEpochChainReseeds`、`testHoldTimerSaturates`、`testFactoryPresetHumanizeDefaults`、`testLatencyModeDeferredApply`、`testFactoryPresetResetsHumanizeNoteTrans`、`testLimiterGrPublished`、`testHumanizeRecurrenceMatchesDirectExp`、パーサー単体テスト `StrictParseTest`（36 ケース）。このうち元の6件（`testLimiterGrPublished` を除く）は修正前コードで失敗することをスクラッチで確認済み。`testHumanizeRecurrenceMatchesDirectExp` は旧式との一致を保証するもので、修正前コードでは旧式そのもののため通る（ゲート版に対しては持ち上げ時に最大約0.05の差で失敗する）。`StrictParseTest` は旧意味のスタブ（先頭の数値だけ読み取り、末尾のゴミを無視し、失敗時0.0）で最初の厳密ケース（`"12abc"`）で失敗することをスクラッチで確認済み。ヘッダーが新設のため修正前コードではコンパイルできない）。
- IntegrationTest からレイテンシ切替の非同期更新を同期的に適用するためのテスト用フック `applyPendingLatencyModeNow()` をプロセッサに追加した（製品コードからは呼ばれない。`AsyncUpdater` は private 継承のためテスト側からは呼べない。`JUCE_ASSERT_MESSAGE_THREAD` を付け、メッセージスレッド以外からの呼び出しを防ぐ。オーディオスレッドから呼ぶと `suspendProcessing` でデッドロックするため）。
- サイドバー廃止の残り物だった `onSidebar` 分岐を除去した（設定する箇所がなくなったデッドコード）。
- `processBlockBypassed` からも playhead を更新するようにし、バイパス中の再生状態が古くならないようにした（既定値は引き続き再生中とみなす。playhead がない場合も再生中とみなす保守的な選択）。
- 別途検討事項：`prepareToPlay()` 1 回のゼロクリア量は約 1.87 MB（`PitchDetector::reset()` を 2 回呼ぶためリングが 2 回ゼロクリアされる重複がある。P0-1 の範囲外のため変更していない）。
- 判別テストなし：P0-2 (a)、P1-3、P1-4 (a)、P2-a、P2-b／`isHostPlaying()`（既存のピッチ精度テストで守るか、出力同一性による設計上の理由）。P0-2 (a) は IntegrationTest からも観測できない（ミュート中は `pushSample` が false を返すためテレメトリが更新されない）。
