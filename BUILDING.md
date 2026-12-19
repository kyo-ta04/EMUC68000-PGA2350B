# EMUC68000-PGA2350B ビルド環境セットアップ手順（Windows 11 / VS Code）

2026-12-19 に別PC（Windows 11、新規クローン）で実際に通した手順のまとめ。

## 前提

- 対象ブランチは `muse_develop`（HEAD `b90690f` 時点）。`rebuild.ps1`、`.vscode/` 一式、CMakeLists の ASCII 化はまだ `main` に入っていないので、main をクローンすると下記の罠が全部復活する。
- 構成：Pico SDK 2.3.1 / ツールチェーン 15_2_Rel1 / picotool 2.3.1 / ボード `pimoroni_pga2350`（RP2350B、PSRAM CS = GP47）。版数は `CMakeLists.txt` 冒頭で固定されている。

## 手順

1. **VS Code と Raspberry Pi Pico 拡張を入れる。**
   SDK・ツールチェーン・CMake・Ninja・picotool は拡張が `~\.pico-sdk` 配下に入れる。手動インストールは不要。
2. **repo をクローンして、VS Code で repo ルートを開く。**
   開くのは `CMakeLists.txt` のあるフォルダそのもの。`build` フォルダを開くと構成に失敗する。
3. **右下ステータスバーで確認する。**
   `Compile / Run / Pico SDK: 2.3.1 / Board: pimoroni_pga2350` が出ていれば取り込み済み。Import の通知は出ない（`.vscode/` が repo に入っているため）。
4. **初回ビルドはスクリプトで。**
   ```powershell
   .\rebuild.ps1 -Clean
   ```
   Ninja の PATH 通し、Release 固定、構成＋ビルド、UF2 のパス・サイズ・HEAD 表示までやる。2回目以降は `.\rebuild.ps1`（差分ビルド）。
5. **成功の目安。**
   `[94/94] Linking CXX executable EMUC68000-PGA2350B.elf` で終わり、`build\EMUC68000-PGA2350B.uf2` ができる。R2.12a イメージ（`d38d1e9`）時点のサイズは 1,267,712 バイト。ペイロードが変わればサイズも変わる。

## 罠（全部 2026-12-19 に実踏みしたもの）

- **CMakeLists.txt は ASCII のみ。** 日本語コメントが1行あるだけで Pico 拡張の Import が黙って失敗する（`.vscode` が生成されず、起動のたびに Import 通知、基板メニューなし）。C ソース側の日本語コメントは無関係。
- **Debug 構成でビルドしない。** VS Code の CMake Tools 拡張が `build\` を勝手に Debug で再構成することがあり、Debug ビルドはアセンブラで死ぬ（`.time_critical` コードの dwarf/leb128 未定義シンボル）。ファームのタイミング前提も Release。repo の `.vscode/settings.json` が自動再構成を止めているが、怪しいときは `.\rebuild.ps1 -Clean` で Release に戻す。右下の Compile ボタンは構成が Debug のままだとそのまま走るので、ビルドはスクリプト経由が安全。
- **素の PowerShell には Ninja の PATH がない。** 手で `cmake -S . -B build -G Ninja` すると `CMAKE_MAKE_PROGRAM is not set` で止まる。`rebuild.ps1` が `~\.pico-sdk` 配下の Ninja を探して PATH に足す。
- **未追跡ファイルがあると pull が止まる。** 手元で作った `rebuild.ps1` や `.vscode\` がある状態で pull すると上書き拒否になる。先に消してから pull する。
- **`.vscode/` の中身は相対パス指定のみ**（`${userHome}` / `${env:USERPROFILE}` 等）。絶対パスやユーザー名は入っていないので、別PC・別ユーザーでもそのまま使える。前提は部品が `~\.pico-sdk` 配下に版数固定で入っていること（Pico 拡張の標準配置）。

## 残件

- Copilot が `albatross (Preview)` で固定され 400 エラーになる件は未解決（後回し中）。手動モデル選択は有料プランのみで、Free は Auto のみ。直すなら新規チャット／サインアウト→イン／拡張更新の順に試す。
- `muse_develop` の main マージとタグ付けは Kyo のタイミングで。マージされれば、この手順の「ブランチ注意」は不要になる。
