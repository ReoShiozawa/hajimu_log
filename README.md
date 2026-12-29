# hajimu_log

## 公式パッケージの導入

v0.1.1 の対象は macOS arm64、Linux x64（Ubuntu 24.04）、Windows x64（MSYS2 UCRT64）です。はじむ v1.6.0 を使用します。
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
|記録 / write|h, level, message, dict|記録なら真、対象外なら偽|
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
