# TODO

未着手・保留中の作業。完了したら該当項目を削除する。
設計の詳細は [FSController/design_document.md](FSController/design_document.md) を参照。

## PCクライアントをMSFSと同時に自動起動する

MSFSは起動時に `exe.xml` に書かれたプログラムを一緒に起動する(SimConnectの準備が済んでから起動するので、
接続は失敗しない)。Steam版の置き場所は `%APPDATA%\Microsoft Flight Simulator 2024\exe.xml`。
今のクライアントは接続を1回しか試みず、コンソールのウィンドウも出るので、先にクライアントを直す。

1. **クライアントの改良**(`SimConnect_FSController/`)
   - コントローラーが見つかるまで数秒おきに接続を試みる。途中で切れたらつなぎ直す
   - SimConnectも同様に、MSFSが起動するまで待つ(手で先に起動した場合のため)
   - MSFSが終了したらクライアントも終了する(今もそうなっている)
   - 二重起動を防ぐ。**後から起動した方が前のものを終わらせて入れ替わる**(MSFSが落ちて残ったものを、次の自動起動で片付けるため)
   - **Releaseはコンソール無し**(Windowsサブシステム)。**Debugはコンソールのまま**にして開発に使う。
     ウィンドウが無いので、Releaseの出力はログファイルに書く。受信データの16進ダンプは出さない
2. **導入スクリプト**(PowerShell、`SimConnect_FSController/tools/` に置く)
   - Releaseをビルドし、exeを決まった場所(`%LOCALAPPDATA%\FSController\`)へコピーする。
     ビルド先を直接指すと、MSFSの起動中はexeが使用中で、開発のビルドが上書きに失敗するため
   - `exe.xml` に本機の項目を足す。**既にあれば、他のアドオンの項目は残し、本機の項目だけを足すか置き換える**
   - 外すとき用に、本機の項目だけを消すオプションも付ける
   - **実行はユーザーが通常のPowerShellで行う**(ClaudeのアプリからはAppData配下に書いても
     MSFSから見えないことがあるため)
3. **実機での確認**
   - コントローラーの電源を後から入れても、表示が出る
   - 途中でコントローラーの電源を切って入れ直しても、表示が戻る
   - MSFSを終了すると、クライアントも終了する(タスクマネージャーで確認)
4. **文書**: README.mdの「動かすには」に導入スクリプトの使い方を書き、この項目を消す

## ハードウェア設計(完了、2026-12-06)

回路仕様([circuit_design.md](FSController/circuit_design.md))、LTspiceでの検証([LTspice/](LTspice/))、
KiCadでの回路図・基板([KiCad/README.md](KiCad/README.md))、筐体([enclosure_design.md](FSController/enclosure_design.md))、
組立と通電後の確認([KiCad/bringup_log.md](KiCad/bringup_log.md))まで済んだ。
