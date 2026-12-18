# 受け渡しマニフェスト — イメージ世代判別対応（2026-12-05）

## 更新 2026-12-18 R2.12a 潜在バグ修正像取り込み（FW r212a-2026-12-18a）

- R2.12a 像へ差し替え。潜在バグ3件の修正（SUBBUF
  ガード: 配列次元 16 以上 `?BS`／添字入れ子 9 段以上
  `?OM`、無効スロット LOAD/OPEN `?FC`、SAVE 容量超過
  切り捨て `?FC`＋名前登録取消）。通常プログラムの
  意味論・トークン・unit 形式（MBC2）は不変。
  FW_REV は R2.12 の r212-2026-12-18a に対し、段名
  R2.12a をそのまま入れた r212a-2026-12-18a とした。
- ピン：rd-c 30122 / 41184（A0E0）、rvm 32766 / 47913
  （BB29）。BASIC.COM ファイル 30138 / 39057（9891）、
  RVM.COM ファイル 32782 / 24285（5EDD）。BCOMP.BAS
  46430/D4CF、BCOMP.UNT 31750/FFEE、ASCIIART.UNT
  329/682B は不変。目録 11 件 221154 B（+14 B）。
  DIR 表示はヘッダ込み全体、起動 IMAGES/バナーは
  ペイロード pin（設計通り）。
- 生成：firmware-cmdmode/gen_redesign_images.py
  --rev "R2.12a 2026-12-18"、自己検証（再抽出バイト
  一致・COMペイロード照合・sum再計算・MBC2
  declared-length/trailer）PASS。ホストテスト全 PASS
  （com_verify / catalog / shell_integration 291 /
  shell_core 1154 / aux_regs 47。軽検証。リンク適合の
  証拠にはしない）。
- SRAM 見込み：像・目録は flash 側 const で目録
  +14 B、FW_REV 文字列 +1 B、SRAM 常駐配列の
  追加・変更なし。ただし padding 込みセクション合計は
  .map 実測が正で、**リンク未証明**（Kyo ビルド時に
  flash_catalog 含む .rodata と SRAM .data/.bss 合計を
  確認すること）。旧 uf2・スクリーンショット保持、
  新規 uf2 は Kyo ビルド時に追加。

## 更新 2026-12-18 R2.12 整理段像取り込み（FW r212-2026-12-18a）

- R2.12 像へ差し替え。整理段（FOR/WHILE フレーム・
  一時記述子・TEMPF/RNDX の FAC 像整形、GOSUB marker
  廃止、FAC 文字列像化）に加え、**文字列 255 文字
  上限を撤廃（上限 65,535 文字、意味論変更）**し、
  **unit 形式を MBC1 → MBC2 へ変更した。旧 unit は
  無効で LOAD ERROR になるため、既存 unit は全て
  再生成が必要**（目録内 BCOMP.UNT / ASCIIART.UNT は
  MBC2 版に差し替え済み）。LBLTAB/FNTABV の重なり
  解消、トークン $FE 拡張接頭予約宣言。MKF$/CVF は
  packed 5B 形式を維持。1 行 255 字仕様は維持。
- シェル側の unit magic 判定（sh_unt_verify /
  sh_classify_launch、COMPILE 成功検証）を MBC1 →
  MBC2 へ更新。スロット内の旧 MBC1 unit は分類・検証
  とも対象外になる（再生成必須の案内どおり）。
- ピン：rd-c 30122 / 49501（C15D）、rvm 32752 / 6729
  （1A49）。BASIC.COM ファイル 30138 / 53975（D2D7）、
  RVM.COM ファイル 32768 / 17888（45E0）。BCOMP.BAS
  46430/D4CF、BCOMP.UNT 31750/FFEE、ASCIIART.UNT
  329/682B。目録 11 件 221140 B（−19 B）。DIR 表示は
  ヘッダ込み全体、起動 IMAGES/バナーはペイロード pin
  （設計通り）。
- 生成：firmware-cmdmode/gen_redesign_images.py
  --rev "R2.12 2026-12-18"、自己検証（再抽出バイト
  一致・COMペイロード照合・sum再計算・MBC2
  declared-length/trailer）PASS。ホストテスト全 PASS
  （軽検証。リンク適合の証拠にはしない）。
- SRAM 見込み：像・目録は flash 側 const で目録
  −19 B、FW_REV 文字列同長、シェル magic 文字列同長、
  SRAM 常駐配列の追加・変更なし。ただし padding 込み
  セクション合計は .map 実測が正で、**リンク未証明**
  （Kyo ビルド時に flash_catalog 含む .rodata と
  SRAM .data/.bss 合計を確認すること）。旧 uf2・
  スクリーンショット保持、新規 uf2 は Kyo ビルド時に追加。

## 更新 2026-12-17 R2.10 整理段像取り込み（FW r210-2026-12-17a）

- R2.10「整理段」像へ差し替え。エラー入口表化、
  行検索の可変ステップ疎索引化（線形走査退役）、
  文字列 GC のアドレス窓分割収集化（原典方式退役）、
  型旗の単一型コード化（INT の FP 影遅延化）。
  意味論・unit 形式・BCOMP は不変、ASCIIART UNIT
  321/A63D 不変。
- USR 境界契約は保持（影実体化、USRTYP 鏡写し、
  FACTYP=1＋FACINT で INT 結果宣言）。ただし FACTYP
  セルは USR ABI 専用となり、式評価後に PEEK で
  読んでも直近の FAC 型は反映されない。
- 速度は boss-compile −2.6%、ASCIIART は同一測定法で
  interp +1.4% / RVM +1.0% の微減速（予測未達を
  受け入れ済み）。64K バナーは R2.10-64KB REV.1。
- ピン：rd-c 30122 / 30039（7557）、rvm 32746 / 55532
  （D8EC）。BASIC.COM ファイル 30138 / 10199（27D7）、
  RVM.COM ファイル 32762 / 14379（382B）。目録 11 件
  221159 B（−18 B）。slot7 unit 321/A63D 不変。
  DIR 表示はヘッダ込み全体、起動 IMAGES/バナーは
  ペイロード pin（設計通り）。
- ファーム側コード変更は FW_REV と像・目録再生成
  のみ。生成：firmware-cmdmode/gen_redesign_images.py
  --rev "R2.10 2026-12-17"、自己検証（再抽出バイト
  一致・COMペイロード照合・sum再計算）PASS。
  SRAM 常駐は不変見込み（像は flash catalog、目録
  −18 B、FW_REV 文字列 +1 B、padding 込みでも flash
  側は縮小側）。リンク適合は未証明（.map は repo 内に
  無く、Kyo ビルド時に flash_catalog 含む .rodata と
  SRAM .data/.bss 合計を確認すること）。
  ホストテスト全 PASS（軽検証。リンク適合の証拠には
  しない）。旧 uf2・スクリーン
  ショット保持、新規 uf2 は Kyo ビルド時に追加。

## 更新 2026-12-17 R2.9 2ndリデザイン像取り込み（FW r29-2026-12-17a）

MS-BASIC 68K R2.9（仮想ZP廃止A5相対・VM PC A3、FP境界、
R1値スタックFAC像、R3 FAC/ARGレジスタ形配置）の像を
収録。ファーム側コード変更は FW_REV と像・目録再生成
のみ（bus_emu・シェルは 11b のまま。EhBASIC 不変）。

- ピン：rd-c 30122 / 64135（FA87）、rvm 32764 / 16187
  （3F3B）。BASIC.COM ファイル 30138 / 32201（7DC9）、
  RVM.COM ファイル 32780 / 718（02CE）。目録 11 件
  221177 B（+26 B）。slot7 unit 321/A63D 不変。
- FW r28-2026-12-11b以降、コンパイル版INPUT後半と
  MKI$がrvm配置重なり（fileio末尾がhi ORGを136B
  上書き）で壊れていた。R2.9像で修正済み。あわせて
  VM SGNが正数で−1を返す既存バグを修正。
- USR ABIは破壊的変更（shimなし）：FAC新配置
  （+0..+3仮数long、+4指数、+5 FACOV、+6符号）。
  旧配置前提のユーザ機械語ルーチンは互換でない。
- IF/WHILEの文字列条件は常に偽（?TMにしない仕様）。
- 意味論・unit形式・BCOMPは不変。ASCIIART UNIT
  321/A63D不変。ASCIIARTサイクル RVM 391.5M /
  interp 841.0M。
- 生成：firmware-cmdmode/gen_redesign_images.py
  --rev "R2.9 2026-12-17"、自己検証（再抽出バイト
  一致・COMペイロード照合・sum再計算）PASS。
  リンク適合は未証明（手元にarm gcc/pico-sdkなし。
  Kyoビルド時に.mapのflash_catalog含む.rodataと
  SRAM .data/.bss合計を確認すること）。旧uf2保持。

## 更新 2026-12-11 改行許容 CR/LF/CRLF（FW r28-2026-12-11b）

Tera Term 送信の改行コード（CR / LF / CRLF）全許容
（Kyo 要望 2026-12-11 14:56）。ファーム側コード変更は
FW_REV と像・目録再生成のみ（bus_emu・シェルは
09c のまま。EhBASIC 不変）。

- コンソール入力（INLIN）：LF でも行が確定する
  （空バッファの LF は吸収＝CRLF の尾を捨てる）。
  INPUT の返答も同様。
- テープ読み（TGLINE）：CR でも行が確定し、
  CRLF/LFCR 対の尾は吸収（LINE INPUT# に空行が
  増えない。真の空行 CR CR / LF LF は保持）。
  EOF は最終行直後で正確（先読み＋保留方式）。
  LOAD の sum 検証は不変（全バイト計上）。
- ピン：rd-c 30122 / 1202（04B2、主部余裕 148 B。
  サイズ不変）、rvm 32738 / 60602（サイズ不変）。
  BASIC.COM ファイル 30138 / 2585（0A19）、
  RVM.COM ファイル 32754 / 64251（FAFB）。
  目録 11 件 221151 B 不変。
- 検証：sim ゲート軽量全 PASS（suite/suite-strict
  798/798 実走、bcomp 44/44、boss-compile
  91,636,400,000 サイクル同値、suite-strict-mez
  75/75）、.S 分岐監査 0 bad、ファームホスト
  テスト全 PASS。実機確認は Step 8 スポット
  確認対象（LF 送信の貼付けで格納・実行）。

## 更新 2026-12-11 ファイル面ポリッシュ（FW r28-2026-12-11a）

BASIC 側の表示・解決の小修正 2 件（Kyo 要望）。
ファーム側コード変更は FW_REV と像・目録再生成のみ
（bus_emu・シェルは 09c のまま）。

- FILES のスロット番号を行末（幅 2）へ移動し、
  シェル DIR と同順（名前・バイト数・R/W・sum・
  番号。長さ 0 の行は sum 欄を空白で埋める）。
- 裸名の読み系（LOAD / OPEN INPUT）に B: フォール
  バックを追加：A: に無ければ B: 目録を探す
  （A:→B: 固定順。書込み系の裸名は A: 割当のまま、
  明示 `A:` の読みは A: のみ、KILL の裸 B 名は
  `?FC ERROR`）。`LOAD "ASCIIART.BAS"` で B: の
  絵が読める。
- ピン：rd-c 30122 / 33828（8424、主部余裕 326 B。
  サイズ不変）、rvm 32738 / 62838 バイト不変。
  BASIC.COM ファイル 30138 / 2846。目録 11 件
  221151 B 不変。
- 検証：sim ゲート軽量全 PASS（suite/suite-strict
  749/749 実走、bcomp 44/44、boss-compile
  91,636,300,000 サイクル同値、suite-strict-mez
  69/69）、Step5 プローブ 55 件 PASS（?FC 11 件）、
  .S 分岐監査 0 bad、ファームホストテスト全 PASS。
  実機確認は Step 8 スポット確認対象。

## 更新 2026-12-09 DIR スロット番号表示（FW r28-2026-12-09c）

表示のみの変更（Kyo 要望）。DOS 顔 DIR の各行で
SUM の後にスロット番号を付ける
（例 BASIC.COM 30138 33C1 10）。単一ファイル
DIR も同形。ベンチ顔・/W は不変。イメージ・
目録・ピン不変。ホストテスト全 PASS（軽検証）。

## 更新 2026-12-08 R2.8 最終収録追加（FW r28-2026-12-08j）

R2.8 クローズ後の収録追加。目録データのみの変更で、
イメージ（rd-c/rvm）はバイト不変。R2.8a は将来の
バグ修正段として予約する。

- B: 目録に ASCIIART.BAS（314 B / D05D）を追加
  （10 件 220837 B → 11 件 221151 B）。スロット
  割り当ては ASCIIART.UNT（12）の直後が
  ASCIIART.BAS（13）となり、以降の目録ファイルは
  1 スロットずつ後ろへずれる（SCOPY.BAS は 18）。
- ASCIIART.BAS は ASCIIART.UNT の MBC1 バイトコード
  から復元したソース（redesign/rvm/asciiart.bas）。
  bcomp.py 再コンパイルが UNT とバイト一致
  （321/A63D、cmp equal）することで証明。生成ピンに
  asciiart.bas 314/D05D を追加し、目録ソースと
  出荷ユニットの乖離を生成時に止める。
- ピン：rd-c 30122 / 65450、rvm 32738 / 62838
  （F576）とも不変。COM ペイロード・UNT トレーラは
  gen の再抽出検証で全件一致。
- 検証（軽量確認のみ、重い確認はバッチへ）：build
  ゲート判定流用 PASS、asciiart ゲート実走 PASS
  （新 emu ハッシュ 5a7f0495）、ホストテスト
  1617 ok 全 PASS（目録件数・スロット番号の期待値
  更新＋COMPILE B:ASCIIART.BAS 確認追加）、sim
  プローブ（LOAD "B:ASCIIART.BAS"→RUN の絵が
  ゴールデン一致、実機コンパイラ BCOMP.BAS 経由の
  コンパイル結果が ASCIIART.UNT とバイト一致）、
  sim make test R1/R2/R3 全 PASS（R2 フィクスチャは
  スロット 8–18 に再生成）。emu 依存 12 ゲートの
  再走は次のまとめた確認へ回す。
- §8 実機は FW i・目録 10 件で実施済み。FW j は
  スポット確認対象（起動ピン照合と DIR B: 11 件、
  BASIC から LOAD "B:ASCIIART.BAS" して RUN）。

## 更新 2026-12-08 R2.8 §8 修正バッチ（FW r28-2026-12-08i）

§8 実機で判明した4件の修正（OPS RULE ①'、実機
確認後にフルゲート）。

- RVM_LOAD の S リトライ: テープ DATA 読みの間欠
  バイト化け（正常ユニットでも LOAD ERROR S）に
  対し、トレーラ sum 不一致時のみ巻き戻して
  最大2回まで読み直す（スロット再選択込み）。
  M/L/A/T は即時失敗のまま。
- 手動 LOAD ERROR の復帰先を RUN 待ちへ戻した
  （Step4 回帰: インタプリタ READY. では RUN が
  無効で再試行できなかった）。AUTO は不変。
- COMPILE/BUILD の src 拡張子なし名に .BAS を
  補完（B:SCOPY 形含む）。
- RUN の拡張子なし名を裸名探索順（.COM→.UNT→
  .BAS）で補完。検証失敗は Bad command に統一
  （従来 RUN TEST は File not found だった）。
- ピン: rd-c 30122 / 65450 バイト不変、rvm
  32738 / 62838（F576、主部余裕 50 B／高位
  30 B）。RVM.COM 32754 / EA3F。目録再生成済み
  （10 件 220837 B）。ホストテスト 1599 ok 全
  PASS、hw8 プローブ全 PASS（emu/emu_strict）、
  軽ゲート PASS（build/asciiart/nvars0 実走）。
- プロンプト末尾空白なし（FW h、a67bf5a）も
  含む。

## 更新 2026-12-08 R2.8 §8 実機修正 — シェル改行 CRLF 化（FW r28-2026-12-08g）

§8 実機で判明した表示バグの修正（OPS RULE ①'、
実機再確認後にフル扱い）。Tera Term 受信 CR 設定で
シェルプロンプトが階段表示になっていた。原因は
シェル生成の改行 3 箇所（行確定時・DEL 確認後・
TYPE 中断時）が putchar_raw('\n') の LF のみで、
printf 経由（Pico stdio が CRLF 化）と食い違って
いたこと。

- shell_newline() を新設し上記 3 箇所を CRLF 化。
  printf 経由の起動・DIR 等は現状維持（二重 CR
  なし）。行エディタ再描画の CR は現状維持。
- TYPE のファイル内容素通しは生バイトのまま
  （CRLF ファイルの二重化なしをホストテストで
  固定）。
- PUNCH は printf 経路のためワイヤ上は従来から
  CRLF。往復の成立をホストテストで確認した際に
  LOAD 受信側の CR 耐性不足が判明したため併せて
  修正: ヘッダ前の空行読み飛ばし（CRLF 送信の
  余り LF 対策）、uu デコーダの行終端に CR を
  追加（CR のみ送信でも往復成立）。
- イメージ・目録・bus_emu 無変更（gen 再実行で
  生成物バイト不変）。ホストテスト 1588 ok
  全 PASS（+8）、ゲート 13 件 PASS（判定流用）。

## 更新 2026-12-08 R2.8 Step7 — ワイルドカード層（FW r28-2026-12-08f）

判断リスト項目 10（設計メモ §2 ワイルドカード行・
§11 Step7）。シェル動詞 DIR / DEL / COPY / MOVE / REN
に `*` `?` パターンの反復形を追加。シェル層のみの
変更で、bus_emu・目録・イメージは無変更。

- 照合器（shell_core.h 純部品）: 名前を最初の `.`
  で語幹／拡張子に分け、DOS FCB 意味論で照合
  （`*` は欄の残り全部、`?` は任意1文字または末尾
  充填、ドットなしパターンは拡張子不問、`FOO.` は
  拡張子なしのみ）。無名スロットの擬似名 SLOTn も
  照合対象（同名の実ファイルがあるときは実名優先
  で擬似名は影になる）。非表示 B: 行と空スロット
  は対象外。
- DIR: パターン絞り込み表示。フッタ件数は一致
  件数、A: 空きスロット数は全体のまま。一致なしは
  `File not found`。ベンチ顔（PROMPT SLOT）でも
  表示名照合で絞り込む。
- DEL: 一致全件が対象。確認は現行形（ファイル
  ごと、`/Y` で抑止）。B: は各件非表示化
  （read-only は件ごとに `Access denied`）。成功は
  件数集計 `N file(s) deleted`。
- COPY: 複数ソース→ドライブ宛（`COPY B:*.BAS A:`、
  宛省略は現行ドライブ）を反復。ファイル名宛は
  単一一致時のみ許可し、複数一致は
  `Invalid parameter`。宛先パターンは
  `Invalid file name`（改名は REN で）。B: 宛は
  `Access denied`。自己コピーは件ごとに
  `File cannot be copied onto itself`。成功は
  件数集計 `N file(s) copied`（0 件でも出す）。
- MOVE: COPY と同じ反復形（宛先必須）。ドライブ
  間は従来どおり `Access denied`。同ドライブ宛は
  単一形の文言（A: `Duplicate file name or file
  not found` / B: `Invalid file name`）を1回出す
  （ドライブ間 MOVE 禁止のため一括移動の実用形は
  無い。改名一括は REN が担う）。
- REN: 語幹写像を実装（棚上げなし）。
  `REN *.BAS *.BAK` 形で、`?` は元の同位置文字を
  写し、`*` は残りを写す（DOS FCB 写像）。ドット
  なし新パターンは拡張子を保持。件ごとに写像→
  重複検査→改名し、失敗は件ごとに文言を出して
  続行、成功は `N file(s) renamed`。
- TYPE / PUNCH / DUMP / LOAD / NAME / ATTRIB /
  COMPILE 等の単一対象動詞はワイルドカードを
  受け付けず `Invalid file name`（従来の名前検証
  で弾かれることをテストで固定）。BASIC 側
  filespec にもワイルドカードは無い。

検証: ファームホストテスト全 PASS（1580 ok、
Step5 の 1378 から +202。新規マッチャ／写像／
収集／DIR パターンの純部品テストと動詞反復の
統合テスト）。sim ゲート 13 件全 PASS（イメージ
無変更のため Step5 判定キー rdc65450 / rvm26523
を流用。目録再生成はバイト不変を照合）。
rd-c 30122 / 65450、rvm 32738 / 26523 とも不変。
実機確認は §8 手順で（DIR *.BAS、COPY B:*.BAS A:、
REN *.BAS *.BAK、DEL *.BAK の確認フロー）。

## 更新 2026-12-08 R2.8 Step5 — rd-c ドライブ filespec＋FILES 空スキップ＋CMD4 非表示マスク（FW r28-2026-12-08e）

判断リスト項目 17–21・32（設計メモ §4・§13 変更
7・8・9）。BASIC 側のファイルスペックにドライブ形
`"A:名前"` / `"B:名前"` が入る（rd-c のみ。rvm の
filespec 意味論は不変）。

- BASIC.COM payload: 30122 bytes / sum 65450（FFAA）、
  rev "R2.8 2026-12-08"（サイズ不変、RENUM 高位 ORG
  がイメージ末尾を固定するため。主部余り 358 B）。
  RVM.COM payload は 32738 / 26523 で Step4 と
  バイト同一（ビルド照合済み）。
- A: は PSRAM スロット 0–7、B: は FLASH 目録帯
  （スロット 8 以降、CMD4 走査、目録上限 32）。
  読み系は一致スロットで従来経路。書き系は B: が
  ?FC（読み取り専用）、A: はドライブ内同名が別
  スロットにあれば ?FC（重複拒否）、無ければ空き
  スロット（無名・長さ 0 の先頭）へ自動割当。
  数値形 `"n"` / `"n:名前"` と名前形（A: 扱い）は
  不変で、旗艦の数値 OPEN は無変更で通る。
- FILES: 空スロット（無名・長さ 0）は非表示、
  名前付き 0 バイトは表示、無名・長さ>0 は SLOTn
  表示、B: 目録も R- で連続表示（書式は従来どおり）。
- ファーム CMD4 マスク: シェル DEL で非表示化した
  B: ファイルは CMD4 が名前長 0 を返す（BASIC の
  FILES / `"B:名前"` 解決からも消える。数値指定の
  DATA 読みは不変）。バス周期内の追加はフラグ参照
  1 回のみ（O(1) 維持）。b_hidden の定義を名前
  チャンネル部へ移動。
- 目録: BASIC.COM ファイル 30138 / 33C1 へ更新。
  目録総計 220837 bytes（不変）。

検証: sim ゲート 13 件全 PASS（ディスクログ由来。
suite 749/749、suite-strict 749/749、bcomp 44/44、
boss-compile 91,636,300,000 サイクルで Step4 と
同値、interp-boss 111,866,100,000 サイクルで
ゴールデン一致）。Step5 プローブ 48 ステップ全
PASS（emu / emu_strict とも。?FC は期待どおり
10 件）。ファームホストテスト全 PASS（1378 ok、
CMD4 マスクの新規 15 件含む）。sim 側は目録帯
鏡写し（TAPE_SLOTS 40、CMD4 目録名、選択範囲
ガード、スナップショット EMU3SNP2）を追加し、
sim_catalog.h を生成経路から出力（単一経路）。
実機確認は §8 手順で（§1 写真照合は IMAGES の
BASIC.COM payload sum FFAA が新しい照合点）。

## 更新 2026-12-08 R2.8 Step4 — RVM バッチ（AUTO 応答・STAT・UNIT 行）（FW r28-2026-12-08d）

B案の RVM 側（設計メモ §8）。Step3 の AUTO 起動配線に
RVM イメージが応答するようになり、RUN / COMPILE / BUILD
の end-to-end が閉じる。ファーム側コード変更は
FW_REV と目録再生成のみ（bus_emu・シェルは Step3 のまま）。

- RVM.COM payload: 32738 bytes / sum 26523（679B）、
  rev "R2.8 2026-12-08"。BASIC.COM payload は
  30122 / 56015 で不変（rd-c バイト不変をビルド照合）。
- 専用バナー: `### MS-BASIC 68K RVM ###` /
  `COPYRIGHT 1977 BY MICROSOFT CO.` /
  `BYTECODE RUNTIME` / ` 98304 BYTES FOR UNITS`
  （BYTES FREE 行と計算コードは廃止）。手動 V は
  バナー→`READY.`→RUN→`RVM UNIT <size>/<sum>`→実行→
  `READY.`（SYSTEM でシェル帰還、[V] の SYSTEM 文を
  実体化）。AUTO（RVMCTL bit0）はバナー・READY. なしで
  即ロードし、終了時に RVMSTAT へ STAT
  （0=正常 END、1=ロード失敗、2=異常停止）を書いて
  SYSCTL 退出。VERBOSE（bit1、シェル /V）では AUTO
  でもバナー＋ロード失敗理由文字（S/M/L/A/T）＋
  `TAIL <len>:"..."` エコーを出す。
- ロード失敗は両モードで `LOAD ERROR` を表示
  （手動は READY. 復帰）。ユニットヘッダ検査
  （オフセット範囲・DATA 偶数・nvars 上限）を追加。
- STOP は専用 opcode 77 で異常停止（STAT 2）に集約
  （BCOMP.BAS / bcomp.py とも対応。BCOMP の致命
  エラー STOP が slot7 残留の BCOMP.UNT コピーで
  COMPILE 成功と誤認される穴を塞いだ。旧ユニットの
  STOP は END と同じ STAT 0 のまま）。opcode 表と
  CALLFN 表に範囲ガード追加（範囲外は異常停止）。
- 目録: BCOMP.BAS 46453 / FBE7、BCOMP.UNT
  31760 / 5468（トレーラ 4F67）へ更新。目録総計
  220837 bytes。

検証: sim ゲート 13 件全 PASS（ディスクログ由来。
suite 748/748、bcomp 44/44、boss-compile
91,636,300,000 サイクル、rvm-boss 38,610,500,000
サイクル）。Step4 対象プローブ全 PASS（AUTO
STAT 0/1/2、理由文字 5 種＋ヘッダ異常 2 種、
VERBOSE 一式、テール読み、手動回帰、COMPILE
パイプライン成功・失敗、emu_strict でも全 PASS）。
実機確認は §8 手順で（§1 写真照合は IMAGES の
目録名表示と RVM payload sum 679B が新しい照合点）。

## 更新 2026-12-08 R2.8 Step3 — COMPILE/RUN/BUILD 自動実行＋bus_emu reg12/14（FW r28-2026-12-08c）

B案のシェル側配線（設計メモ §6、§7、§13-1/5/6）。
RVM イメージ側の AUTO 応答は Step4 で、現行 RVM では
AUTO 起動しても RUN 待ちに入る（実機 end-to-end は
Step4 完了まで閉じない）。

- bus_emu: テープ範囲を `(adrs - TAPE_BASE) <= 14u`
  の符号なし差分比較1回に変更し、reg12/14 を連鎖末尾に
  追加。$80E10C RVMCTL（R bit0=AUTO、bit1=VERBOSE／
  W無視）、$80E10D RVMSTAT（R STAT／W 0/1/2＝STAT
  設定＋退出）、$80E10E TAILLEN（R 0-126／W カーソル
  リセット）、$80E10F TAILDAT（R 次バイト）。実体と
  アクセサは新規 `aux_regs.h`（テール/AUTO/STAT 変数を
  移設）。既存経路の比較回数はソースレベルで不変〜減
  （DATA/STATUS 連鎖位置不変、ACIA 経路不変、テープ
  範囲判定 2→1）。実逆アセンブル命令数比較はビルド
  環境で要確認（VM に SDK なし）。
- `COMPILE src [dst] [/V]`: src→slot6、B:BCOMP.UNT→
  slot7（スクラッチ正式化、保存・復元なし）、RVM を
  AUTO 起動。帰還後に slot7 を検証（MBC1＋宣言長＋
  BSDトレーラ常時）し、成功（STAT==0 かつ検証合格）
  なら宛先へ写して `<dst> <size> <sum>` 表示、失敗は
  `COMPILE FAILED`。dst 省略時は src 主名＋.UNT を A: へ。
  STAT 1/2 では slot7 に BCOMP.UNT コピーが残り検証に
  合格し得るため、成功条件は STAT==0 を併せて要求する
  （自己コンパイルの sum 不変ケースは STAT0＋検証合格
  で成功する）。
- `RUN file.UNT [tail] [/V]` と裸名 UNT 起動は AUTO 経路
  へ切替（slot7 コピー＋テール設定＋AUTO 起動）。`BUILD
  src [tail] [/V]` は COMPILE＋RUN 連結（失敗時 RUN しない。
  テールは RUN 段で設定、COMPILE 段は空）。帰還表示は
  STAT 0 無言、/V 時のみ `STAT <n>` 1行（STAT 1/2 の
  詳細は Step4 の VM 側表示）。手動 E/M/R/V と COM
  セッションは STAT 無視のまま不変。HELP に COMPILE/
  BUILD 行追加。
- パイプライン状態機械と既定宛先名導出は shell_core.h
  の純粋部品（sh_pipe_on_return、sh_compile_dst_name）。

検証: ホストテスト全件 PASS（ok 1363行。test_aux_regs
47件、test_shell_core 1006件、統合193件含む）。
統合ハーネスは起動/帰還スタブ（slot7 への出力書込み＋
aux_rvmstat_write）で STAT 0/1/2・検証合格/不合格・
自己コンパイル型・dst 省略/指定/数値/B:拒否・/V 表示・
BUILD 連結と失敗時非実行を検証。Pico 実ビルド・実機
確認・逆アセンブル比較は未実施（§8 手順で実施予定）。

## 更新 2026-12-08 R2.8 Step2 — シェル DOS寄せ本体（FW r28-2026-12-08b）

シェル全面改修（設計メモ §1-§3、§13-3）。A:=PSRAM
（スロット0-7）、B:=FLASH 目録。プロンプトは `A> `/`B> `
（`PROMPT SLOT` のベンチ顔では現行 `<slot>> `）。純粋部品
`shell_core.h`（名前/filespec/解決/検索検証/DIR書式/
uuencode・uudecode/DUMP行/行編集）を Core0 シェルが駆動
する形で実装。bus_emu 本体とテープ6ワード、LOAD
プロトコル、Ctrl-\ / SYSTEM 帰還は不変。

動詞: `DIR [spec] [/P] [/W]`、`TYPE file [/P]`、
`COPY src [dst]`、`MOVE src dst`、`DEL file [/Y]`
（別名 `KILL`）、`REN old new`、`NAME spec`（旧形互換）、
`LOAD [spec]`（別名 `L`、`$0` はイメージ受信）、
`PUNCH file`、`DUMP file [/start[,len]]`、`CLS`、`VER`、
`CHKDSK`、`PATH [A:;B:]`、`DRIVE`、`VERIFY [ON|OFF]`、
`ATTRIB [+R|-R] file`、`PROMPT [SLOT|DOS]`、
`RUN file [tail]`、`BASIC [tail]`、`HELP`、`S`、`G`、`Q`、
`E`/`M`/`R`/`V`、ドライブ切替 `A:`/`B:`、スロット選択
`n`。動詞不一致時は裸ファイル名起動（PATH 順に
`.COM`→`.UNT`→実在ファイル、検証失敗は次候補へ行かず
エラー、`.BAS` のみは COMPILE 案内）。

書式・文言: DIR は節ヘッダ＋`%-17s%7lu %04X` 行＋末尾
件数（A: は空き数、B: 改変時は `(modified)`）。空
スロット非表示、無名・長さ>0 は `SLOTn` 表示。成功行は
`1 file(s) copied` 等。エラーは DOS 語彙で統一
（Bad command or file name / File not found /
Invalid switch / Access denied / Disk full / Invalid file name /
Duplicate file name or file not found /
File cannot be copied onto itself /
Invalid drive specification /
Program too big to fit in memory）。DEL は既定で
`Delete <name> (Y/N)? ` 確認（`/Y` で抑止）。B: の
揮発編集は `ATTRIB -R` 解禁時のみ（改名はオーバーレイ、
DEL は非表示化、再起動で目録に戻る）。行編集は
←→/Home/End/Delete＋履歴（↑↓）。S は IMAGE 行・
現在ドライブ/スロット行・非既定時のみ SETTINGS 1行・
ベンチ顔カタログ・クロック行。

既知の制限（後段 Step で解消）:

- ワイルドカード `*`/`?` 未対応（Step7。現状は
  Invalid file name）。
- `COMPILE`/`BUILD` 未実装（Step3。現状は
  Bad command or file name、HELP にも未掲載）。
- テール/AUTO のバス配線（$80E10C-F）は Step3。
  本 Step は内部変数の定義と起動時設定のみで、
  RUN/裸名 UNT 起動も現状は RVM 手動形（READY.→RUN）
  で動く。
- DIR `/P` の `-- More --` は23行停止だが、現行
  件数（A: 最大8件、B: 10件）では1画面に収まり
  停止しない（機構は TYPE `/P` と共通で検証済み）。

検証: Pico スタブで `-fsyntax-only -Wall -Wextra`
警告なし（実 shell_core.h 使用）。実ソース抽出
ハーネス（`firmware-cmdmode/hosttest/
test_shell_integration.c`、shell_loop 駆動・printf
捕捉・PSRAM ホスト差し替え）138件全合格
（DIR/COPY/MOVE/DEL確認/REN/NAME/LOAD往復/
PUNCH/DUMP/CHKDSK/PATH/ATTRIB/裸名起動/
RUN テール/行編集履歴/Ctrl-C 中断等）。
Pico 実ビルドと実機確認は §8 手順で実施予定
（VM に SDK なし）。

## 更新 2026-12-08 R2.8 Step1 — B:目録化＋COMヘッダ（FW r28-2026-12-08a）

FLASH スロット8-15 の固定×8方式を廃止し、B: 目録（上限32件、
SLOT 値8以降＝目録番号）へ移行。E/M/R/V イメージは B: の
COM ファイルとして収録され、起動時 IMAGES は COM 行の生成表示。
ピン数字（ペイロード size/sum）は従来通りで §1 写真照合の
数値は不変（行の名前が目録名になり M/E 行にも sum/rev が出る）。

B: 目録（ファイル実バイト数＋全体sum／COMはペイロード size/sum 並記）:

| ファイル | 種別 | ファイル長 | ファイルsum | ペイロード長 | ペイロードsum | rev |
|---|---|---|---|---|---|---|
| EHBASIC.COM | COM | 16400 | C637 | 16384 | B8C0 | EhBASIC 3.54 |
| MSBASIC.COM | COM | 16614 | DC8B | 16598 | 1A49 | MS-BASIC 68K phase1 |
| BASIC.COM | COM | 30138 | 40C2 | 30122 | DACF (56015) | R2.7 2026-12-07 |
| RVM.COM | COM | 32754 | 7177 | 32738 | 8906 (35078) | R2.7 2026-12-07 |
| ASCIIART.UNT | UNT | 321 | A63D | — | — | — |
| BCOMP.BAS | BAS | 46363 | 9320 | — | — | — |
| ASM.BAS | BAS | 42272 | 63F7 | — | — | — |
| BCOMP.UNT | UNT | 31740 | A25D | — | — | — |
| SLOTCOPY.BAS | BAS | 2293 | E0A6 | — | — | — |
| SCOPY.BAS | BAS | 1832 | 7B5A | — | — | — |

合計 220727 B。COM ヘッダ16バイト（`M68K`＋ペイロード長BE32＋
ペイロードBSD sum BE16＋版1＋ロードアドレスBE32）。COM
ペイロードは従来 .bin とバイト同一（生成時自己照合済み）。

生成: `firmware-cmdmode/gen_redesign_images.py --rev "R2.7 2026-12-07"`
が `flash_catalog.h/.c` を生成（ピン照合・再抽出バイト一致・
UNT トレーラ検証付き）。PC側 COM 化は `firmware-cmdmode/mkcom.py`。
EHBASIC.COM の入力マスターは `firmware-cmdmode/ehbasic.bin`
（16384/B8C0、旧 ehbasic.c からの抽出。消すと再生成できない）。

ファーム側: SLOT 8以降＝目録番号（表引き O(1)）、CMD4 は目録名を
返す、NAMECMD 3/6 は目録帯で無効（name_stat=0xFF）。旧生成物
（ehbasic.c、msbasic68k-*.c、asciiart_unit.*、flash_slots.h）は
目録へ統合し削除。テープ6ワードと bus_emu デコード範囲は不変。

検証: ホストテスト（`firmware-cmdmode/hosttest/run_hosttests.sh`、
COM検証＋目録引き、117件）合格。Pico 実ビルドは VM に SDK が
無いため未実施（Kyo ビルドで bus_emu 逆アセンブル命令数比較を
併せて実施予定）。実機確認は R2.8 §8 手順で実施予定。

## 更新 2026-12-07 高位移動＋STRING$ — 容量確保と STRING$ 実装

カーソル編集後の容量逼迫（rd-c 主部余裕 290 B、rvm
主部 30 B）への対応。断捨離は Kyo 判断で見送り
（文字列 PUSH/POP・SWAP は棚に戻す）、高位移動で
余裕を作り、STRING$ を実装した。

1. 高位移動（配置のみ）: rd-c は RENUM 本体 940 B を
   $7200 高位へ（主部余裕 290 → 1,128 B）。rvm は
   FN PEEK/DEEK/LEEK を高位へ（主部余裕 34 B／高位
   30 B。次回の rvm 成長は断捨離か再配置が前提）。
2. STRING$: `STRING$(n, コード)` / `STRING$(n, "文字列")`
   をインタプリタ＋VM（CALLFN 33）＋両コンパイラに
   実装。n 負 `?FC`、255 超 `?LS`、空文字列 `?IQ`
   （ASC("") の裁定。VM の ASC("") 無言 END も ?IQ へ
   統一）。
3. 検証: 13 ゲート全 PASS（スイート 748/748、
   BCOMP テスト 44/44、boss-compile 91,947,700,000、
   interp-boss 111,866,100,000、rvm-boss
   38,300,600,000）。自己コンパイル
   43,142,500,000 サイクルでバイト一致。実機確認は
   §1 再照合＋§7（項目 5 STRING$／RENUM 高位実行）
   ＋§4 中で実施予定。
4. イメージ: [R] rd-c 30122 B / sum 56015、
   [V] rvm 32738 B / sum 35078、slot7 321 / A63D
   （不変）。FW_REV r27-2026-12-07e。BCOMP.BAS
   46363 / 9320、BCOMP.UNT 31740 / A25D
   （bench-r27 ペイロード再生成済み）。

## 更新 2026-12-07 カーソル編集 — INLIN カーソル化（←→/Delete/Home/End、CSI+SS3 両形式）

Kyo が WSL2 sim の EDIT で発見した「←キーで戻すと
行が崩れる」への対応。行入力 INLIN が ESC/[ を文字
として格納していたのが原因で、行入力にカーソルを
持たせた（FW 側の変更は FW_REV のみ。バイト経路は
素通しなので Tera Term でも sim でも同じ挙動）。

1. カーソル編集: ←→移動、途中挿入、BS/DEL は
   カーソル左削除、Delete はカーソル位置削除、
   Home/End は行頭/行末。READY/INPUT/AUTO/EDIT の
   提示行すべてで有効（コンパイル版 INPUT 含む）。
   シーケンスは CSI（ESC [）と SS3（ESC O）の
   両形式を受け付け、未知シーケンス（上下矢印等）
   は読み捨てる。上下矢印の履歴は未対応。
2. 配置: rvm 主部が $7000 カーネル窓に食い込んだ
   ため、s2 の配列/文字列エントリ塊を高位配置
   （$7940-）へ移動（配置のみ、意味論不変）。
3. 検証: 13 ゲート全 PASS（スイート 733/733、
   BCOMP テスト 43/43、boss-compile
   91,796,400,000、interp-boss 111,865,300,000、
   rvm-boss 38,334,100,000）。sim プローブで
   EDIT/INPUT/満杯/CTRL-C/コンパイル版 INPUT の
   途中編集を確認。実機確認は §7 項目 4
   （カーソル編集プローブ）で実施予定。
4. イメージ: [R] rd-c 28384 B / sum 17908、
   [V] rvm 32662 B / sum 22658、slot7 321 / A63D
   （不変）。FW_REV r27-2026-12-07d。BCOMP.BAS /
   BCOMP.UNT は不変（45957/F3C3、31437/1312）。
   余裕: rd-c 290 B、rvm 主部 30 B / 高位 106 B。
   メモ: redesign-r27-cursor-results-2026-12-07.md。

## 更新 2026-12-07 バグ出し＋DOS寄せ — 型付き DATA / ON / DEF FN / SGN / AUTO・EDIT・DELETE

R2.7 ステージクローズ前のバグ出しバッチ。差分テスト
3 バッチ（d01–d55）で黙殺誤コンパイルを洗い出して
修正し、コンパイル方言と編集コマンドを DOS-BASIC に
寄せた（エラー文フルワード化は棚、シェル DOS 寄せは
次回）。

1. バグ修正: READY での迷子 BREAK（CURLIN 未初期化で
   `BREAK IN <直前の行>` と出ていた）、指数リテラル
   `1E10` の BCOMP.BAS 黙殺誤コンパイル、READ 配列
   要素の黙殺誤コンパイル、SGN 欠落（配列参照化）、
   ON 範囲外のエラー種別（?FC→?IQ）、文字列 DATA
   項目の数値 READ の緩さ（`12X`→?SN）。
2. コンパイル方言: 型付き DATA プール（数値/文字列/
   空項目、型変換、配列要素 READ、RESTORE）、
   ON GOTO/GOSUB、DEF FN（実行時登録。再定義と
   未定義 ?UF も原典どおり）、SGN。
3. インタプリタ: AUTO / EDIT / DELETE 追加（[R]
   専用、[V] は ?SN）。BCOMP のエラーに行番号、
   32 行ごとの進捗表示。
4. 検証: 13 ゲート全 PASS（スイート 724/724、BCOMP
   テスト 44/44、boss-compile 91,787,800,000、
   interp-boss / rvm-boss 同値、slot5 ゴールデン不変）。

- FW_REV `r27-2026-12-07c`
- [R] **28,000 バイト、sum 50791**、rev `R2.7 2026-12-07`
- [V] **32,298 バイト、sum 59526**、rev `R2.7 2026-12-07`
- slot7 ユニット: 321 バイト、sum A63D（不変）
- BCOMP.UNT: 31,437 バイト、sum 1312。BCOMP.BAS
  45,957 バイト、sum F3C3（bench-r27/ ペイロード
  再生成済み）
- 実機スモーク §7（READY CTRL-C、AUTO/EDIT/DELETE、
  DATA/ON/FN/SGN コンパイル実行）を
  firmware-r27-bench-procedure-2026-12-06.md に追加。
  §4 中の期待値は約2時間57分に更新

## 更新 2026-12-07 VM INPUT 拡張 — コンパイル方言に INPUT / INPUT$ / ELSE

実機スモーク §5 で SLOTCOPY.BAS がコンパイルできなかった
（BCOMP ERROR: NOT ASSIGNMENT）ことへの対応。コンパイル
方言にコンソール INPUT、INPUT$、ELSE が無かった。

1. VM に INPUT（opcode 67）と INPUT$（CALLFN 31）を
   追加。INPUT はインタプリタと同じ意味論（プロンプト
   文字列リテラル、"?? " 継続、?REDO FROM START、
   ?EXTRA IGNORED）。空行はプログラム終了（VM に
   CONT が無い）。INPUT$ は件数 0–255、EOF で短縮。
2. BCOMP.BAS / bcomp.py / bcomp-fileio3.bas に INPUT 文、
   INPUT$、ELSE のコンパイル対応。ELSE は最近傍 IF
   束縛で、仕様A の行末スキップを遅延パッチで再現。
   SLOTCOPY.BAS がコンパイル可能になった
   （ユニット 1623 バイト、両コンパイラでバイト一致）。
3. 付随修正: 高位配置の ORG 巻き戻しでファイル系
   ハンドラ末尾が無言上書きされていた事故を修正
   （ORG $7800→$7C00、build.py に ORG 巻き戻し
   ゲート追加）。BCOMP.BAS の DIM 上限を旗艦実測に
   合わせて絞った（プログラム成長で文字列空間が
   上限に達し boss-compile が ?OM になったため）。
4. 検証: 13 ゲート全 PASS（bcomp 35/35、boss-compile
   90,103,500,000 サイクル、rvm-boss 38,334,100,000、
   slot5 ゴールデン不変）。t34 INPUT$ / t35 INPUT /
   t36 ELSE を追加し、t35 はインタプリタ実行と
   出力完全一致を確認。

- FW_REV `r27-2026-12-07b`
- [R] **27,320 バイト、sum 39455**、rev `R2.7 2026-12-07`（不変）
- [V] **32,048 バイト、sum 3002**、rev `R2.7 2026-12-07`
- slot7 ユニット: 321 バイト、sum A63D（不変）
- BCOMP.UNT（機上コンパイル用ユニット）: 27,560 バイト、
  sum F5B6。BCOMP.BAS 39,189 バイト、sum 30B0
- 実機スモーク §6（コンパイル版 SLOTCOPY）を
  firmware-r27-bench-procedure-2026-12-06.md に追加

## 更新 2026-12-07 R2.7 スモーク修正 — ELSE 文末チェック／LOAD 堅牢化／UART 受信復帰

実機スモーク §4 の準備中に発見した4件の修正。

1. THEN 側にファイル系文等を置くと ELSE で ?SN に
   なる文末チェックの穴（11か所が ELSE トークンを
   弾いていた。NEW/CLR/END/RESTORE/STOP は無言の
   no-op だった）を修正。NEW は READY 直行に。
2. 実機 LOAD が間欠的に ?SN になる問題への対策:
   TGLINE / INPUT$ の DATA 読みにペーシング
   （約110サイクル間隔）、LOAD は BSD sum を
   ファーム側 sum と照合し最大3回リトライ。
3. LOAD ?SN の真因（後日判明）: CRUNCH 終了時の
   A6=BUF-1 を EXEC が文末として読み、INPUT が
   置いた ',' センチネルを誤認していた（INPUT
   実行後の LOAD が全て ?SN になる既存バグ）。
   LOAD は復帰前に A6 を NUL に置くよう修正。
   2 の対策は保険として併存。
4. INPUT の入力待ち中 CTRL-C が効かなかった穴
   （INLIN が $03 を通常文字として飲み込んで
   いた）を修正。本家どおり BREAK し、CONT は
   INPUT 文を再実行して再プロンプトする。
5. SAVE の出力形式を行末 CRLF に変更し、プログラム
   テキストの正規形を CRLF に決定（旧: 各行の前に
   CRLF。LOAD→SAVE の往復で1行あたり1バイト増え
   sum が変わっていた。実機で slotcopy が
   2295→2362 に増えた件）。現役マスターを CRLF に
   変換済みで、PC マスターと往復でバイト一致する。
6. uart_task の受信リングバッファ（64B、R2.6b-fix1
   で追加）を削除し、1バイトゲート式に復帰
   （バッファリングは取りこぼしの原因になるため。
   68K が RX を消費しない間 Ctrl-\ が効かない
   ことがあるのは承知の上）。

- FW_REV `r27-2026-12-07`
- [R] **27,320 バイト、sum 39455**、rev `R2.7 2026-12-07`
- [V] **31,024 バイト、sum 60125**、rev `R2.7 2026-12-07`
- slot7 ユニット: 321 バイト、sum A63D（不変）
- MC68K_CLK 4 MHz（不変）
- 検証: suite 709/709（ELSE 終端・INPUT ^C・
  INPUT 後 LOAD の回帰込み）。ゲート数値は
  gate-logs で確認。生成物は再抽出バイト一致＋
  ホスト gcc で _size/_sum/_rev 照合済み。
  実機確認は §4 ベンチで兼ねる（LOAD の ?SN が
  消えるか、INPUT 中の CTRL-C、スロットコピーの
  ベリファイ）。

起動後にこう見えるはず（照合用）:

```
FW: r27-2026-12-07
[R] MS-BASIC 68K R2.7: 27320 bytes, sum 39455, rev R2.7 2026-12-07
[V] MS-BASIC 68K RVM: 31024 bytes, sum 60125, rev R2.7 2026-12-07
    slot7 unit: 321 bytes, sum A63D
MC68K_CLK = 4000.000kHz..
```

## 更新 2026-12-06 R2.7 — WHILE/WEND/EXIT＋旗艦書き直し

R2.7 Batch A1–A3 の一括反映。インタプリタに
WHILE/WEND/EXIT FOR/EXIT WHILE を追加、クランチャを
丸読み化（詰め書き廃止）、ROL/ROR 32bit 廃止、
ラベル上限 512＋ハッシュ化、SCANLP の EXIT
オペランド修正、WHILE フレームの GOSUB スコープ
局所化。VM に POPFOR（opcode 66）追加、ROL/ROR の
CALLFN 廃止。旗艦 ASM.BAS / BCOMP.BAS はラベル＋
WHILE で書き直し済み（sim 検証完了）。
ファーム本体の変更は表示名・FW_REV・クロックのみ。

- FW_REV `r27-2026-12-06`
- [R] **27,012 バイト、sum 62810**、rev `R2.7 2026-12-06`
- [V] **30,950 バイト、sum 33151**、rev `R2.7 2026-12-06`
- slot7 ユニット: 321 バイト、sum A63D（不変）
- MC68K_CLK を 5 MHz → **4 MHz** に変更（運用決定
  2026-12-05 への追随。5 MHz はシェル版でテープ
  DATA 読みが取りこぼすため）
- 検証: full tier 12 ゲート ALL PASS（suite 683/683、
  boss-compile 89,524,800,000 ユニット一致、
  interp-boss 111,344,200,000、rvm-boss
  38,240,200,000。数値は gate-logs で確認）。
  生成物は再抽出バイト一致＋ホスト gcc で
  _size/_sum/_rev 照合済み。実機確認はこれから
  （手順書 `firmware-r27-bench-procedure-2026-12-06.md`）。

起動後にこう見えるはず（照合用）:

```
EMUC68000-PGA2350B Rev1.0
FW: r27-2026-12-06
...
IMAGES:
[M] MS-BASIC 68K: <M のバイト数> bytes
[R] MS-BASIC 68K R2.7: 27012 bytes, sum 62810, rev R2.7 2026-12-06
[V] MS-BASIC 68K RVM: 30950 bytes, sum 33151, rev R2.7 2026-12-06
    slot7 unit: 321 bytes, sum A63D
[E] <E の名前>: <E のバイト数> bytes
MC68K_CLK = 4000.000kHz..
```

## 更新 2026-12-06 R2.6b-vmfileio — コンパイラ側ファイル系

VM にファイル系を追加 (OPEN/CLOSE/PRINT#/LINE INPUT#/
EOF/MKI$、PRINT# は文字列形のみ、SYSTEM は END に落とす)。
チャネル中核は rd-c/rvm 共有。ファーム本体は不変、
イメージ再生成のみ。

- [R] **26,478 バイト、sum 31651**、rev `R2.6b-vmfileio 2026-12-06`
- [V] **30,558 バイト、sum 47355**
- 検証: batch ゲート ALL PASS、コンパイル済み書き替え版
  BCOMP 小・中ユニット一致 (sim)。実機確認はこれから。

## 更新 2026-12-05 shell-3 — バスデコード高速経路 (試行)

fix1 ビルドで 5 MHz が通らなくなった (4 MHz では動作) ため、
bus_emu のデコード順を変更: bit23=0 は即メモリー経路へ
(I/O は $80E000 / $80E100 のみ)。テープ DATA/STATUS も
PSRAM 直接経路に簡略化。意味論は不変。FW_REV
`shell-2026-12-05-3`、イメージは fix1 のまま。
5 MHz で通らなければ当面 4 MHz 運用で諦める (Kyo 判断)。

## 更新 2026-12-05 R2.6b-fix1 — 名前チャンネルのバス周期超過修正

実機初回確認で `LOAD "PROG1.BAS"` がハング（Ctrl-\\ でも脱出不可）。
原因: 名前照会の strcmp 走査・登録 memcpy・CMD5 の sum 全走査を
Core1 のバス周期内で実行しており、5 MHz ノーウェイトでは次の
命令フェッチを取りこぼした（FILES の FLASH 長 $FF0000、sum 上位
00 も同じ取りこぼし）。

修正: ファーム側コマンドは全て O(1)。照会走査は BASIC 側へ移動
（CMD4 で全スロット走査）、登録は直接書き込み方式（CMD6→
NAMEDAT→CMD1）、sum は書き込み時の増分維持、FLASH 長は SRAM
側に保持、名前チャンネル関数は SRAM 配置。uart_task は受信を
常時吸い上げ、Ctrl-\\ を未読バイトの後ろに埋めない。

- FW_REV `shell-2026-12-05-2`
- [R] **26,468 バイト、sum 24668**、rev `R2.6b-fix1 2026-12-05`
- [V] 28,314 バイト、sum 33546（中身不変、rev のみ更新）
- 検証: batch ゲート ALL PASS（suite 625/625、strict 含む）

## 更新 2026-12-05 R2.6b — DOS-BASIC スキン＋シェル化

ベースは muse_develop `6faf328`（stage2-fix2）。設計は
`redesign-r26b-dosbasic-skin-design-2026-12-05.md`（Kyo 承認
「推奨で」＋空スロットはエラー＋純プロンプト）。

変更ファイル:

| ファイル | 中身 |
|---|---|
| `EMUC68000-PGA2350B.c` | シェル化（純プロンプト `<slot>> `、DIR / LOAD / NAME / KILL / E M R V / G / S / Q / HELP / `n:`）、名前表＋名前チャンネル（$80E107-$80E10B）、SYSCTL 退出、スロット 8-15（FLASH 後半 8MB）の均一化、LOAD ヘッダ名前欄、FW_REV `shell-2026-12-05` |
| `msbasic68k-rd-c.c` | **26,422 バイト、sum 36719**、rev `R2.6b 2026-12-05`（ファイルスペック、FILES / KILL / WRITE# / SYSTEM、空スロット ?FC） |
| `msbasic68k-rvm.c` | **28,314 バイト、sum 33546**、rev `R2.6b 2026-12-05`（RESLST 追加分のみ。ユニット形式は不変） |
| `flash_slots.h` | **新規**。FLASH スロット 8-15 の焼き込みメタデータ（生成物。現状全スロット空） |

起動後にこう見えるはず（照合用）:

```
EMUC68000-PGA2350B Rev1.0
FW: shell-2026-12-05
...
IMAGES:
[M] MS-BASIC 68K: <M のバイト数> bytes
[R] MS-BASIC 68K R2.6b: 26422 bytes, sum 36719, rev R2.6b 2026-12-05
[V] MS-BASIC 68K RVM: 28314 bytes, sum 33546, rev R2.6b 2026-12-05
    slot7 unit: 321 bytes, sum A63D
[E] test3: <E のバイト数> bytes
RESET-ON
CLK-OFF
0>
```

- ブートメニューは廃止。起動直後からシェル（純プロンプト）。
- `DIR` は全 16 スロットのカタログ（番号・名前・バイト数・R/W・sum）。
  BASIC の `FILES` と同書式。FLASH 帯 8-15 は現状すべて空で `R-`。
- `R` で BASIC 起動。`SYSTEM` または Ctrl-\ でシェルへ戻る。
- `V` は slot7 が空のときだけ ASCIIART を仕込む（名前 ASCIIART.UNT）。
- 検証: バッチゲート ALL PASS（スイート 625/625、strict 含む、
  boss-compile ユニット一致）。生成 .c はホスト gcc でコンパイル確認。
  ファーム .c 本体のビルドは従来どおりそちらでお願いします。
- `MC68K_CLK` は触っていません。

## 更新 2026-12-05 fix2 — INPUT$ 件数バグ修正（[R] のみ）

`INPUT$(n,#ch)` が件数を無視して EOF まで読んでいたバグの修正。
原因: FE_INPS が GETBYTE の戻り（D2.B のみ有効、上位バイト不定）を
ワードで駐車し、件数比較にゴミが混ざっていた。復帰後にバイトへ
マスク（+4 バイト）。rd-c が 25,100／20004 → **25,104／58362**、
rev は両イメージとも `R2.6a-stage2-fix2 2026-12-05`（[V] の中身は
28,180／31895 で不変）。検証: バッチゲート ALL PASS（スイート
592/592、部分読みの回帰チェック追加済み）。ファーム .c は無変更
（FW_REV は cmdmode-2026-12-05-2 のまま）。

## 更新 2026-12-05-2 — S 表示にスロット sum を追加

Kyo の提案（2026-12-05）。`cmd_status`（S コマンド）で、埋まっている
スロットを `SLOT n: <wp> bytes, sum XXXX` と表示する（BSD sum は
既存の bsd_sum_update でその場で計算、空スロットは従来どおり）。
これで L ロードや起動時の仕込みが S だけで照合できる。
FW_REV は `cmdmode-2026-12-05-2`。変更は EMUC68000-PGA2350B.c の
FW_REV と cmd_status のみ。

## 更新 2026-12-05 fix1 — RVM FOR 奇数アドレス修正

実機でのみ V（RVM）が落ちていた件の修正。原因: RVM_FORF／FORI が
4 バイトの出口オペランドを `MOVE.L (A5),-(SP)` で読んでおり、バイト
詰めのコード列でオペランドが奇数アドレスに来ると実機 68000 が
アドレスエラー例外を起こしていた（sim の通常 emu は再現しない）。
修正: オペランドを D0 にバイト単位で組み立ててからロングで積む。
rvm イメージが 28,134／2655 → **28,180／31895** に変わり、rev は
両イメージとも `R2.6a-stage2-fix1 2026-12-05`。rd-c の中身
（25,100／20004）は不変で rev のみ更新。検証: バッチゲート ALL PASS
＋ 新設の emu_strict ゲート（midboss-strict／asciiart-strict）PASS。
ファーム .c 本体はこの更新では無変更。

承認済み変更案 `image-rev-proposal-2026-12-05.md`（推奨どおり＋食い違い対策
セット）の実施分。68K 側・sim 側は無変更。

## ベース（食い違い対策 #3）

- ファーム .c のベースは **2026-12-04 受け渡し版**
  `firmware-cmdmode/EMUC68000-PGA2350B.c`（40,875 バイト）。
  そちらのツリーの .c がこれと異なる場合は、差分作業の前に知らせてください。
- 差分は表示・命名・メタデータのみ（94 行）。bus_emu／uart_task／tape／
  コマンドモードのロジックには触っていない。

## ファイル一覧（manifest）

| ファイル | 扱い | 中身 |
|---|---|---|
| `EMUC68000-PGA2350B.c` | 差し替え | FW_REV 表示、起動時イメージ一覧、Load 行と S への size/sum/rev 追加、include 名変更 |
| `msbasic68k-rd-c.c` | **新規**（旧 `msbasic68k_rd-c.c` と差し替え） | 25,104 バイト、sum 58362、rev `R2.6a-stage2-fix2 2026-12-05` |
| `msbasic68k-rd-c.h` | **新規**（旧 `msbasic68k_rd-c.h` と差し替え） | extern: `msbasic68k_rd_c[] / _size / _sum / _rev` |
| `msbasic68k-rvm.c` | 差し替え | 28,180 バイト、sum 31895、rev `R2.6a-stage2-fix2 2026-12-05` |
| `msbasic68k_rvm.h` | 差し替え | `_sum / _rev` の extern を追加 |
| `asciiart_unit.c` | 差し替え | 321 バイト、sum A63D、`asciiart_unit_sum` を追加 |
| `asciiart_unit.h` | 差し替え | `asciiart_unit_sum` の extern を追加 |
| `gen_redesign_images.py` | 参考（ツリーに入れる必要なし） | 上記生成物の生成スクリプト。再生成はこの経路のみ |

- **削除**: 旧 `msbasic68k_rd-c.c` / `msbasic68k_rd-c.h`（アンダースコア名）。
- **CMakeLists の変更（1行）**: `msbasic68k_rd-c.c` → `msbasic68k-rd-c.c`。
- 配列名の変更: `MSBASIC68K_RD_C[]` → `msbasic68k_rd_c[]`
  （参照は EMUC68000-PGA2350B.c 内のみで、追随済み）。

## 検証（こちらで実施済み）

- 生成物は生成時に配列を再抽出して生成元 .bin とバイト一致を確認。
- 生成 .c 3点はホスト gcc（-Wall -Wextra）でコンパイルし、埋め込み
  `_size / _sum / _rev` が配列の実測と一致することを確認済み。
- ファーム .c 本体のビルドは従来どおりそちらでお願いします
  （multicore_reset_core1 等の SDK 確認と同じ扱い）。

## 起動後にこう見えるはず（照合用）

```
EMUC68000-PGA2350B Rev1.0
FW: cmdmode-2026-12-05-2
...
IMAGES:
[M] MS-BASIC 68K: <M のバイト数> bytes
[R] MS-BASIC 68K R2.6a: 25104 bytes, sum 58362, rev R2.6a-stage2-fix2 2026-12-05
[V] MS-BASIC 68K RVM: 28180 bytes, sum 31895, rev R2.6a-stage2-fix2 2026-12-05
    slot7 unit: 321 bytes, sum A63D
[E] test3: <E のバイト数> bytes
Boot menu: [M] MS-BASIC 68K  /  [R] MS-BASIC 68K R2.6a  /  [V] MS-BASIC 68K RVM  /  [E] EhBASIC (default)
```

- V 選択時: `Load MS-BASIC 68K RVM: 28180 bytes, sum 31895, rev ...` の後に
  `slot7 unit stocked: 321 bytes, sum A63D`。
- S コマンド: `IMAGE: MS-BASIC 68K RVM: 28180 bytes, sum 31895, rev R2.6a-stage2-fix2 2026-12-05 (V)`。
- 確認手順（対策 #5）: 再ビルド後の最初は、この起動表示か S の写真で
  上記と照合してから機能確認に入ってください。
- `MC68K_CLK` は 5000000u のまま触っていません。
