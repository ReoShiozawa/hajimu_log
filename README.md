# hajimu_log

## v0.2.0 の新機能

[一括記録、時系列・項目別統計、百分位数、度数分布、世代点検](examples/workflow.jp) を追加しました。
ログの世代をまたぐ検索、入れ子の項目のマスク、子ロガーにも対応します。

新機能はこのディレクトリで `make` を実行し、`取り込む "./hajimu_log.hjp" として P` で試せます。

## 公式パッケージの導入

v0.2.0 の対象は macOS arm64、Linux x64（Ubuntu 24.04）、Windows x64（MSYS2 UCRT64）です。はじむ v1.6.0 を使用します。
新しいプロジェクトでは最初に `nihongo pkg init` を実行します。

```sh
nihongo pkg add hajimu_log
```

はじむからは `取り込む "hajimu_log" として P` で使用できます。
以下のビルド手順はソースから開発する場合のものです。

macOS、はじむ v1.6.0、C++17。パッケージ直下で `make`、動作確認は
`make test HAJIMU=../../../jp/nihongo`。
Python 3 はテストの起動・結果検証専用で、利用時は不要です。

失敗は null。直後に `エラー / last_error()` で説明、
`エラー情報 / error_info()` で詳細配列を取得できます。次の通常操作で消えます。

```text
取り込む "hajimu_log" として L
変数 logger = L["開く"]("app.jsonl", "info")
if is_null(logger):
    throw L["エラー"]()
end
L["回転設定"](logger, 1048576, 3)
if is_null(L["マスク設定"](logger, ["token", "password", "秘密"])):
    throw L["エラー"]()
end
L["共通項目"](logger, {"service":"api"})
表示(L["記録"](logger, "warn", "遅延", {"ms":325}))
L["閉じる"](logger)
```

|日本語 / English|引数|結果|
|---|---|---|
|開く / open|path, level|ハンドル h。stdout、stderr またはファイル名|
|閉じる / close|h|ハンドルを破棄、真|
|レベル設定 / set_level|h, level|最小レベルを変更、真|
|有効 / enabled|h, level|記録対象なら真|
|共通項目 / set_context|h, dict|共有する辞書を置換、真|
|マスク設定 / set_redaction|h, keys|マスク対象のキー配列を置換、真|
|パスマスク設定 / set_redaction_paths|h, paths|fields を起点としたマスク対象パスを置換、真|
|記録 / write|h, level, message, dict|記録なら真、対象外なら偽|
|末尾 / tail|h, count|直近のレコードを最大 count 件、古い順の辞書配列で取得|
|検索 / query|h, min_level, fields, count|条件に一致した直近のレコードを同じ順序で取得|
|子ロガー / with_context|h, fields|共通項目を追加した独立したハンドル|
|期間検索 / query_range|h, options, count|期間と条件に一致する直近のレコードを最大 count 件、記録順で取得|
|数値統計 / stats|h, options, path|数値項目の件数、合計、平均、最小・最大値などの辞書|
|項目別件数 / count_by|h, options, path|項目の値ごとに分類した件数の辞書|
|時系列統計 / time_series|h, options, path, unit|UTC 時間帯ごとの数値統計|
|項目別統計 / group_stats|h, options, path, group_path|項目の値ごとの数値統計|
|百分位数 / percentiles|h, options, path, points|指定した百分位数を線形補間で算出|
|度数分布 / histogram|h, options, path, bounds|区間ごとの数値件数|
|世代点検 / inspect_generations|h|世代番号、バイト数、件数、最古・最新時刻の配列|
|一括記録 / write_batch|h, entries|全件検査してから追記。実際に記録した件数|
|回転設定 / set_rotation|h, bytes, keep|ファイルだけ、設定成功で真|
|回転 / rotate|h|手動で世代交代、空または未作成なら偽|

レベルは低い順に 追跡 / trace、デバッグ / debug、情報 / info、警告 / warn、
障害 / error、致命 / fatal。各名称は (h, message) の短縮関数でも使えます。
無効 / off は閾値専用。fatal でもプロセスは停止しません。

1件1行のUTF-8 JSON。timestamp (UTC、ミリ秒)、level、message、fields を出力。
fields は共通項目に記録ごとの辞書をキー単位で上書き。入れ子、配列、真偽値、
有限の数値、文字列、null に対応。メッセージの改行はエスケープします。

マスクは初期状態では無効です。ハンドルごとに空でない文字列を最大1024件指定します。
共通項目と個別項目を統合後、配列内も含めてキーが一致する値全体を
`[REDACTED]` に置換します（ASCII英字の大小は区別しません）。
メッセージ本文・キー名・文字列の内部や出力済みのログには適用しません。
機密値を本文に含めないでください。設定失敗時は直前の設定を維持します。
`L["set_redaction"](logger, [])` で解除すると、保持している共通項目も元の値で出力されます。

自動回転は初期状態で無効。bytes は 0 (無効) から 2147483647、keep は1～100
(初期値3)。追記で上限を超える直前に .1、.2 の順で退避し、最古を置換します。
1件だけで上限を超える場合は分割しません。世代数を減らしても範囲外の旧ファイルは消しません。
世代名はログ専用に確保してください。ログ・世代・ロックはリンク数1の通常ファイルに限定します。
自動回転時は新しい1件を同じディレクトリの一時ファイルに書いて同期後に世代を移動し、
POSIX はハードリンク、Windows は MoveFileExW で公開します。一時ファイルの書き込み・同期失敗では旧世代を移動しません。
通常追記で部分書き込みが生じた場合は、サイズを確認して追記前の長さへの復元を試みます。

## 階層別のマスクとログ検索

```text
取り込む "hajimu_log" として L
変数 h = L["開く"]("orders.jsonl", "info")
if is_null(h):
    throw L["エラー"]()
end
if is_null(L["パスマスク設定"](h, [["customers","id"]])):
    throw L["エラー"]()
end
変数 data = {"id":42, "customers":[{"id":"sample"}], "http":{"status":503,"ms":810}}
if is_null(L["記録"](h, "warn", "再試行", data)):
    throw L["エラー"]()
end
変数 hits = L["検索"](h, "warn", {"http":{"status":503}}, 10)
if is_null(hits):
    throw L["エラー"]()
end
if 長さ(hits) > 0:
    変数 latest = hits[長さ(hits)-1]
    表示(latest["fields"]["id"])
    表示(latest["fields"]["customers"][0]["id"])
end
表示(L["tail"](h, 1)[0]["message"])
L["閉じる"](h)
```

新しいファイルでの結果は `42`、`[REDACTED]`、`再試行` です。

- パスは空でないキー文字列の配列（1～64段、最大1024件）です。ASCII 英字の大小を
  区別せず、配列では全要素に同じ規則を適用します。`"a.b"` は1キーです。
  キー名マスクと併用でき、`L["set_redaction_paths"](h, [])` はパス指定だけを解除します。
  設定失敗時は以前の規則を維持します。対象は fields のみで本文は変わりません。
- `query` は指定レベル以上（off は不可）かつ全条件に合う行を探します。
  記録時の閾値とは独立です。辞書は入れ子を含む部分一致（`{}` は全件）、
  キーの大小は区別し、配列は順序を含めて完全一致、文字列と数値は区別します。
  読み出し時も現在のマスクを適用してから照合します。ファイルは書き換えません。
  記録時にマスク済みの値は解除しても復元できません。
- ファイル専用で、count は1～1000の整数。現在のファイルから `.1` ～ `.keep`
  （初期値3、欠番は無視）の順に末尾から調べ、必要件数で終了します。
  結果は時刻で並べ替えず記録順です。該当なしは空配列。継続監視はしません。
- 走査中は追記・回転と同じロックを保持します。合計16 MiB、1行1 MiB、
  1件および結果全体で各10万値まで（マスク前、配列・辞書自身も含む）。
  走査範囲の不正な JSON、重複キー、形式違い、上限超過は部分結果を返さず null です。
  大量のログでは回転サイズと保持数を調整してください。

## 処理ごとの記録と期間集計

パッケージ直下で `make` 後、`../../../jp/nihongo examples/advanced.jp` を実行します。
[応用例](examples/advanced.jp) は在庫照会の再試行と完了を子ロガーで記録し、
親から同じ期間の記録、警告件数、平均応答時間、応答状態の種類数を調べます。
新しい `advanced.jsonl` での出力は `[REDACTED]`、`1`、`150`、`2`。
実行時はこのファイルに追記し、`advanced.jsonl.lock` も作成します。

`with_context` は親の出力先、回転設定、レベル、マスク、共通項目を複製します。
追加の辞書は共通項目をキー単位で上書きし、後から親の設定を変えても子には反映されません。
各ハンドルを個別に閉じてください。出力ファイルは共有され、子での検索でも
親や他の子が書いた行を読めます。処理を絞る場合は `fields` で指定してください。

```text
取り込む "./hajimu_log.hjp" として L
変数 h = L["開く"]("advanced.jsonl","off")
if is_null(h):
    throw L["エラー"]()
end
変数 opts = {"from":"2026-12-01T00:00:00.000Z","until":"2027-01-01T00:00:00.000Z","min_level":"info","fields":{"処理":"在庫照会"}}
変数 summary = L["数値統計"](h,opts,["応答","時間"])
if is_null(summary):
    throw L["エラー"]()
end
表示(summary["total"])
if summary["count"] > 0:
    表示(summary["mean"])
end
L["閉じる"](h)
```

`options` は次の項目だけを受け付けます。すべて省略可能で、`{}` は全件を対象にします。

- `from` は開始を含み、`until` は終了を含みません。両方指定する場合は開始が終了より前であること。
  ログと同じ UTC の `YYYY-MM-DDTHH:mm:ss.SSSZ` 固定形式（年0001～9999、うるう秒なし）です。
  記録時刻が前後しても各行を判定します。時刻の形式が不正な行はエラーです。
- `min_level` は最低レベル（省略時 trace、off 不可）、`fields` は `query` と同じ
  部分一致の辞書です。読み出すハンドルのマスクを適用した後に照合・集計します。
- `query_range` の count は1～1000です。`stats` と `count_by` は件数で打ち切らず、
  保持世代内の全一致行を走査します。いずれもファイル専用で、前節の走査上限・排他が
  適用されます。期間外の行も走査量に含み、16 MiB を超えると集計途中でも null です。

集計の `path` は `fields` を起点にキー文字列と0始まりの配列添字を組み合わせた
1～64段の配列です（例: `["履歴",0,"時間"]`）。両集計に `total`（一致行数）、
`levels`（6レベル別件数）、`missing`（途中の型違いを含めパスが見つからない件数）が入ります。

- `stats` は `count`（数値件数）、`non_numeric`（null、マスク文字列などの非数値件数）、
  `sum`、`mean`、`min`、`max` を返します。数値がない場合は合計0、平均・最小・最大は null。
  倍精度の補正加算を使い、合計が有限範囲を超えた場合はエラーです。
- `count_by` は `groups` に `{"value":503,"count":2}` のような辞書を件数の多い順で
  返します。文字列、数値、真偽値、null を区別し、1024種類を超えるとエラーです。
  配列・辞書は分類せず `non_scalar` に数えます。

## 一括記録から遅延の分析まで

パッケージ直下で `make` 後、`../../../jp/nihongo examples/workflow.jp` を実行します。
[実行例](examples/workflow.jp) は配送試験の所要時間 30、50、90 を記録し、
時間帯・経路別統計、95パーセンタイル、80を超えた件数、世代の状態を調べます。
新規の `workflow.jsonl` では順に `3`、`1`、`2`、`86`、`1`、`3` を表示します。
再実行は追記です。同じ処理名の既存記録も集計対象になり、`workflow.jsonl.lock` も残ります。

### 時系列・分類・分布

4つの集計はファイル専用です。`options` と `path` は `stats` と共通で、
マスク後の値を使い、世代をまたいで集計します。走査上限は合計16 MiB、1行1 MiB。
`total` と `levels` は数値を持たない行も含む一致行の総数とレベル別件数です。

- `time_series` の `unit` は `秒 / second`、`分 / minute`、`時 / hour`、`日 / day`。
  `buckets` は UTC の区切りに切り下げた `start` の昇順です。開始を含み次の境界を
  含まない区間とし、記録のない区間は省略します。期間指定で区間が一部だけ該当する
  場合も `start` は本来の区間開始時刻です。
- `group_stats` は第3引数に計測値のパス、第4引数に分類のパスを指定します。
  `groups` の各要素の `value` が分類値です。文字列、数値、真偽値、null を区別し、
  分類項目の欠落は `missing_group`、配列・辞書は `non_scalar_group` に数えます。
- 時間帯・分類は各1024区分までです。区分ごとに `stats` と同じ `count`、`sum`、`mean`、
  `min`、`max`、`missing`、`non_numeric`、`total`、`levels` が入ります。
- `percentiles` は0～100の数値を1～256件指定し、`percentiles` と同じ順序で
  `values` を返します。全数値を昇順に並べ、0始まりの `(件数-1) × p / 100` の位置を
  両隣の値から線形補間します。数値がない場合は各結果が null です。
- `histogram` の `bounds` は重複のない昇順の数値を1～256件指定します。`bins` は
  境界数より1つ多い区間の件数です。例: `[50,80]` なら「50以下」「50超80以下」「80超」。
  百分位数と度数分布も数値件数 `count`、欠落 `missing`、非数値 `non_numeric` を返します。

### 記録と点検

- `write_batch` はファイル用ハンドルと `[レベル, 本文, 項目辞書]` の配列（1～1000件）を
  受け取ります。閾値未満の行も引数の形式を検査し、不正なら1件も書き込みません。
  記録対象は共通項目・マスク適用後に1件10万値、1行1 MiB、改行込みの合計16 MiBまでです。
  全件を同じファイルロック内で入力順に追記し、回転は1件ごとに判定します。
  全件対象外なら0です。入出力障害時は途中まで記録されることがあり、自動巻き戻しはしません。
- `inspect_generations` は現在のファイルを `generation: 0` とし、保持世代までの
  存在するファイルを番号順に点検します。`bytes`、`total`、`levels` と、記録時刻の
  最小・最大 `earliest` / `latest`（空なら null）を返し、本文や項目は返しません。
  全行を解析するため集計と同じ走査上限があります。壊れた行があれば null を返し、
  `last_error` に世代番号を含めます。

## 複数プロセスからの記録

同一ホストのローカルファイルでは、全プロセスで同じログパスを開き、
各ハンドルに同じ bytes と keep を指定します。排他の有効化操作は不要です。
初回作成、サイズ判定から自動回転・追記完了まで、および手動回転は
同じ専用ファイル（例: app.jsonl.lock）への flock、Windows では先頭1バイトの
LockFileEx で直列化します。Windows のファイル追記は WriteFile で LF を保持します。

- ロックは取得まで待機し、各操作の終了またはプロセス終了で解放されます。
  ファイル自体は残します。稼働中は削除・移動・置換せず、別のログにも使わないでください。
- 信頼できる書込可能なディレクトリを使用してください。ロックは POSIX で新規作成時0600、
  Windows では親ディレクトリの ACL で保護してください。
  シンボリックリンク等は拒否します。取得失敗時は排他なしで続行せず null を返します。
- 同じ方式に従わない外部ライター、外部ローテーター、ネットワーク共有は対象外です。
  複数世代の一括ロールバックや電源断時の永続性は保証しません。

## ビルド依存

Ubuntu 24.04 は g++ と make、MSYS2 UCRT64 は mingw-w64-ucrt-x86_64-gcc と make。
追加の外部ログライブラリは不要です。Windows のテストは NTFS 上で
mingw-w64-ucrt-x86_64-python を使い、`make test HAJIMU=C:/path/to/hajimu.exe` を実行します。
`make test` では、6プロセスで自動・手動回転を併用し、240件の識別子と世代別サイズを検査します。

`../../../jp/nihongo examples/quickstart.jp` はカレントの app.jsonl に追記します。

### 監査記録に自由本文を入れない

`ジョブ監査 / audit_job(logger, kind, status, job_id, fingerprint, elapsed_ms, diagnostic)`
は、一般の記録と違って自由本文・ロガーの共通項目を含めません。記録する
キーを固定し、メッセージは常に `job_audit` とします。

- kind: import/export/solve/render/save/load/revision/validate/backup
- status: queued/running/success/failed/cancelled/rejected（failedはerror、cancelled/rejectedはwarn、他はinfo）
- job_id: 小文字16進32文字の**ジョブ専用ID**。認証トークンではない独立値を使う。
- fingerprint: 空または小文字16進64文字の**設計データSHA-256**。認証情報のハッシュを使わない。
- elapsed_ms: 非負かつ8640000000以下の経過ミリ秒。時刻とは別。
- diagnostic: none/input/validation/io/timeout/resource/unsupported/internal/conflict

既存の項目マスク・レベル・ファイルローテーションを使い、通常の記録APIは変更しません。
IDや指紋の値が本当に設計データ由来かまでは判別できないので、資格情報を渡さないでください。
stdoutを製品のJSON等の結果に使う場合は、loggerを専用ファイルまたはstderrで開いてください。

### 操作をまたいだ相関監査（開発版）

`操作監査 / audit_operation(h, trace_id, span_id, parent_span_id, generation, kind, status, elapsed_ms, diagnostic)`
は、コンパイル・worker・確定・復旧などを一つの操作として追跡する固定構造の記録です。
IDは小文字16進32文字の独立した相関用ID（空の親IDはルート）、世代は0〜2147483647。
kindは compile/worker/commit/recover/render/import/export/validate、状態は既存ジョブ監査と同じ、
診断は既存コードに stale_generation を追加。所要時間は呼出側の単調時計による経過msです。

`操作追跡 / query_operation(h, trace_id, limit)` は1〜1000件を新しい記録から取得し、
保存順に並べて返します。固定構造を満たさない行、他trace、一般ログを除外し、
現在のマスクを適用します。自由本文・共通項目・認証トークンは含めません。
このログは原因調査の補助であり、操作の承認、改竄防止、実際の処理完了を証明するものではありません。
