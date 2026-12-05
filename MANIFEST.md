# 受け渡しマニフェスト — イメージ世代判別対応（2026-12-05）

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
