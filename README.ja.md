<img width="1454" height="849" alt="Screenshot 2026-08-27 092708" src="https://github.com/user-attachments/assets/b02dc130-7f84-4ab7-bef0-c6c14b4dece0" />


# SpaceSync

> **お知らせ:** OpenVR-SpaceSync は、Nyabsi 氏の
> [OpenVR-SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride) を改変したものです (Copyright (C) 2026 Nyabsi,
> AGPL-3.0)。元の作品への変更は 2026-08-23 から Shinyflvres が行っています。
> 変更内容は [NOTICE.md](NOTICE.md) にあります。ライセンスは AGPL-3.0 のままです。[LICENSE](LICENSE) を参照してください。

SpaceSync は、Lighthouse 機器 (Vive/Tundra トラッカー、Index コントローラー、ベースステーション) を SLAM ヘッドセット (Galaxy XR、Quest、Pico、Pimax、そのほか Virtual Desktop、Steam Link、ALVR などでストリーミングするもの) にぴったり合わせます。ヘッドセットに付けたトラッカー、またはヘッドセット自身のカメラが、2 つのトラッキングシステムの位置関係をドライバーに伝えるので、時間がたってもずれていきません。

Nyabsi 氏の [OpenVR SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride) のフォークで、SpaceOverride は pushrax 氏の [OpenVR SpaceCalibrator](https://github.com/pushrax/OpenVR-SpaceCalibrator) から生まれました。お二人に感謝します。

> ベータ版です。私の環境は Galaxy XR と Virtual Desktop、頭に Vive Tracker 3.0、体にトラッカー 3 個、Index コントローラー 2 本、ベースステーション 4 台です。Quest Pro、Quest 3、Pico 4 でもテストしました。ほかの環境で使っている方は、どうだったか教えてください。

この文書は翻訳です。最新の内容は[英語版 README](README.md) を確認してください。

## 目次

* 言語
  * [English](README.md)
  * [한국어](README.ko.md)
  * [日本語](README.ja.md)
  * [简体中文](README.zh-CN.md)
* [モード](#モード)
* [ほかのツールとの比較](#ほかのツールとの比較): Calcium、Space Calibrator 2.0、LHSync
* [必要なもの](#必要なもの)
  * [Light Sync 対応ヘッドセット](#light-sync-対応ヘッドセット)
* [インストール](#インストール)
  * [Galaxy XR または Quest Pro で Light Sync を使う](#galaxy-xr-または-quest-pro-へのインストール)
  * [Pimax Dream Air で Light Sync を使う](#pimax-dream-air-slam-へのインストール)
* [キャリブレーション](#キャリブレーション)
* [トラブルシューティング](#トラブルシューティング)
* [Light Sync の仕組み](#light-sync-の仕組み)
* [ビルド](#ビルド)
* [クレジットとライセンス](#クレジットとライセンス)

## モード

**HMD 主導 (HMD Driven)** がおすすめです。ヘッドセットは自分の SLAM の位置をそのまま使います。ヘッドトラッカーは SLAM 空間と Lighthouse 空間のオフセットを測るためだけに使い、そのオフセットをすべての Lighthouse 機器に適用します。キャリブレーションは 1 回だけで、ドリフトしません。リセンターが起きると、トラッカーが一度だけ飛んで、すぐに元どおりになります。

**Light Sync 主導 (Light Sync Driven)** (ベータ) は、同じことを頭のトラッカーもキャリブレーションもなしで行います。ヘッドセットのトラッキングカメラがベースステーションの光を見て、SpaceSync がそこからオフセットを計算します。Galaxy XR、Quest Pro、Pimax Dream Air で動きます。[対応ヘッドセットの一覧](#light-sync-対応ヘッドセット)と[くわしい説明](#light-sync-の仕組み)もどうぞ。

**Lighthouse 主導 (Lighthouse Driven)** は SpaceOverride と同じ方式です。ドライバーはヘッドセット自身の位置を捨て、ヘッドトラッカーとキャリブレーション済みのオフセットから位置を作ります。ストリーミングアプリが SteamVR の描画したフレームをそのまま表示する場合に向いています。アプリがヘッドセット自身のトラッキングで再投影する場合は、トラッキングが一瞬途切れたあとに世界全体が数度回ったままになり、視界の端に黒い縁が出ることがあります。Galaxy XR、Vive Pro、Pico 4 では HMD 主導のほうが合っています。

**HMD 主導＋トラッカーなし (HMD Driven + No Tracker)** は、どちらもない場合の代わりです。コントローラーかトラッカーを頭に当てて一度キャリブレーションし、あとは元に戻します。その後はオフセットを測るものがないので、ドリフトします。設定のアライメント維持 (Stay Aligned) はリセンターに追従し、腰のトラッカーでドリフトを遅らせますが、ヘッドトラッカーの代わりにはなりません。Beat Saber を 1 時間なら十分、VRChat で一晩には向きません。

HMD 主導と Lighthouse 主導は同じキャリブレーションを使うので、やり直さずに切り替えられます。

## ほかのツールとの比較

**Calcium** はわざとゆっくり補正するので、大きなリセンターのあとは全部が合うまで 1 分以上かかることがあります。SpaceSync はふつう 0.1 秒ほどです。トラッカーとコントローラーの遅延も補正します。

**Space Calibrator 2.0** は時間とともにドリフトし、精度もかなり落ちます。同じ動きとヘッドトラッカーで行った私のシミュレーションでは、手の位置が 6〜9 cm ずれました。SpaceSync は約 1 cm でした。

**LHSync** は Light Sync と同じくヘッドセットのカメラを使います。ほかの 2 人と一緒に両方をテストしたところ、Light Sync のほうが約 4 倍正確でした。Light Sync は Galaxy XR と Pimax Dream Air でも動きます。

## 必要なもの

* Lighthouse 環境

* 自分で位置をトラッキングするヘッドセット (SLAM)。PICO Connect、Virtual Desktop、ALVR、Steam Link、VIVE Hub、DisplayPort 接続のヘッドセット (Pimax、PSVR2、Reverb G2) はどれも動くはずです

* ヘッドセットにしっかり固定したトラッカー 1 個。Vive Tracker 3.0 はとても良好です。Tundra は Lighthouse 主導では揺れますが、HMD 主導なら問題ありません

### Light Sync 対応ヘッドセット

Light Sync にヘッドトラッカーは不要ですが、次のどれかのヘッドセットが必要です。

* **Samsung Galaxy XR:** KernelSU での root 化と SpaceSync アプリ

* **Meta Quest Pro:** Magisk での root 化と SpaceSync アプリ

* **Pimax Dream Air (SLAM):** Windows と Pimax Play。root 化もアプリも不要です。まだ録画データでしかテストしていません

* **Pimax Dream Air SE (SLAM):** Dream Air と同じですが、まだ誰も試していません

ほかの SLAM ヘッドセットは、どれもヘッドトラッカーと HMD 主導で使えます。

SpaceSync はヘッドセットの root 化を行いません。先に済ませておく必要があります。Galaxy XR と Quest Pro は PC と同じネットワークにつないでください。

ベースステーションは 2.0 か 1.0 が 2 台以上必要で、ときどきヘッドセットから見える必要があります。1.0 対応は新しく、シミュレーションと 3 台の録画データでしかテストしていません。1.0 が 2 台だけの場合は、SpaceSync が探しているあいだ、トラッキングされている機器を手に持つか身につけてください。カメラにはどちらも同じに見えるので、見分ける方法がそれしかありません。

## インストール

SteamVR を閉じ、[リリース](https://github.com/shinyflvre/OpenVR-SpaceSync/releases)の `SpaceSync_Installer.exe` を実行して、SteamVR を起動し直します。Space Calibrator、Calcium、LHSync はオフにしてください。同じ機器を取り合ってしまいます。

ヘッドトラッカーがあるなら、そのまま[キャリブレーション](#キャリブレーション)に進めます。Light Sync を使う場合は続きを読んでください。

### Galaxy XR または Quest Pro へのインストール

ヘッドセット用のアプリは SpaceSync に入っています。USB ケーブルが必要なのは最初の 1 回だけです。

1. ヘッドセットで開発者モードと USB デバッグをオンにします。
   * Galaxy XR: 設定のビルド番号を 7 回タップします。開発者向けオプションが現れ、そこに USB デバッグのスイッチがあります。
   * Quest Pro: スマートフォンの Meta Horizon アプリで開発者モードをオンにします。

2. ヘッドセットをケーブルで PC につなぎます。かぶって、USB デバッグの確認が出たら許可します。

3. PC の SpaceSync で**設定**を開き、**Light Sync 主導**を選びます。手順を案内するウィンドウが開きます。**インストール**をクリックしてください。代わりに**ヘッドセットを探す**が出ている場合は、先にそれをクリックします。ヘッドセットと通信するための adb を、SpaceSync が Google から取得します。

4. ヘッドセットをかぶり、SteamVR を起動します。Light Sync は SteamVR の動作中のみ使えます。次に SpaceSync アプリで**開始**を押し、KernelSU か Magisk に聞かれたら root 権限を許可します。Magisk は 10 秒しか待ちません。間に合わなかったら、Magisk アプリのスーパーユーザーで SpaceSync をオンにして、もう一度開始を押してください。

5. 両方に同じ 6 桁のコードが表示されます。ヘッドセット側で確認します。

これで完了です。ケーブルは外してかまいません。以後は SpaceSync がネットワーク経由で自動的に接続します。

**ケーブルなし:** ヘッドセットの開発者向けオプションでワイヤレスデバッグを開き、**ペア設定コードによるデバイスのペア設定**をタップします。SpaceSync が気づいてコードを聞いてきます。そのあと**インストール**をクリックできます。何も出ない場合はケーブルを使ってください。

**手動:** アプリは SpaceSync のインストール先 (ふつうは `C:\Program Files\SpaceSync`) の `headset\SpaceSync.apk` です。SideQuest か `adb install -r SpaceSync.apk` でインストールします。

**更新:** PC の SpaceSync を更新してヘッドセットのアプリと合わなくなったら、ヘッドセットをつないで同じウィンドウをもう一度開いてください。インストールの代わりに**更新**が出ます。ペアリングのやり直しは不要です。

Quest Pro 対応は新しく、まだあまりテストできていません。

### Pimax Dream Air (SLAM) へのインストール

1. Windows の設定で**プライバシーとセキュリティ > カメラ**を開き、デスクトップアプリのカメラ利用を許可します。このヘッドセットのトラッキングカメラは、Web カメラのように PC につながっています。

2. Pimax Play と SteamVR を起動し、SpaceSync を開きます。

3. **設定**を開いて **Light Sync 主導**を選びます。ヘッドセットへのインストールもペアリングも不要です。

Index コントローラーを使う場合は、Pimax のコントローラーの電源を切っておいてください。入っていると Index コントローラーが SteamVR に表示されません。

## キャリブレーション

Light Sync では不要です。ヘッドセットをかぶって部屋を見回し、円に調整済みと出るまで待ってください。

ほかのモードの手順:

1. トラッカーをヘッドセットに固定します。動かないようにしてください。ずれたらやり直しです。

2. SpaceSync (デスクトップのウィンドウか SteamVR ダッシュボード) を開き、大きな円をクリックします。

3. トラッカーが複数ある場合は、まず頭を動かすように言われます。ヘッドセットに付いているトラッカーを見つけるためです。省略したいときは、始める前に円の下のリストからトラッカーを選びます。トラッカーを振ると、その項目が光ります。HMD 主導＋トラッカーなしでは、コントローラーもリストに出ます。

4. ガイドに従って、左、正面、右、正面、上、正面、下、正面と見ます。なめらかに、ゆっくり動いてください。慣れていれば、ガイドより速くてもかまいません。

5. 完了です。プロファイルは自動で保存され、ドライバーは裏で動き続けます。SteamVR を再起動しても残ります。

結果がしっくりこないときは、設定のキャリブレーション速度を遅くしてもう一度試してください。ふだんは「遅い」がおすすめです。

## トラブルシューティング

視界が急に動いた理由を知りたいときは、**ログ**タブを開いてください。プレイ中もログが更新され、検索はファイル全体が対象です。**コピー**で最新の 5,000 行を、検索中は一致した行だけをコピーできます。[Issue](https://github.com/shinyflvre/OpenVR-SpaceSync/issues) を立てるときは、テキストファイルに貼り付けて添付してください。

ファイル自体は**フォルダーを開く**から開けます。SteamVR フォルダーの `spacesync_driver.log` で、ふつうは `C:\Program Files (x86)\Steam\steamapps\common\SteamVR\` にあります。

### 全般

**SpaceSync ドライバー未読み込み。** SteamVR が起動していて、SteamVR の設定 > スタートアップ/シャットダウン > アドオンの管理で SpaceSync がオンになっている必要があります。

**ドライバーとアプリのバージョンが違います。** SteamVR を再起動してください。それでも出る場合は、インストーラーをもう一度実行します。

**トラッキングが一瞬途切れたあと、視界が回っている、黒い縁が出る、手が目の前にない。** HMD 主導に切り替えてください。

**頭を速く回すとトラッカーが揺れる。** 1 秒ほど止まれば落ち着きます。位置合わせは、頭の動きが穏やかな数秒間の平均で計算しています。

**コントローラーが飛んで、そのあと元に戻る。** ヘッドセットのリセンターや位置の再認識では正常な動きです。位置合わせが追いついているところです (ログでは `Drift jump compensated`)。

**リセンターしていないのに全部が飛ぶ。** おそらく SteamVR がベースステーションの位置を動かしました。「ベースステーションを固定」をオンにしてください。OpenHouse を使っている場合は OpenHouse が処理するので不要です。

**トラッカーが細かく揺れる、または遅れてついてくる。** どちらもスムージングのタブで調整します。揺れには 25 % くらいから始めるのがよく、上げると遅延も増えます。遅延補正の初期値は 40 % です。

**ヘッドトラッカーがずれた可能性があると表示される。** 小さなずれはドライバーが自動で補正します。数度または数 cm を超えると、この警告が出ます。キャリブレーションをやり直すのが確実です。

**ベースステーションのタブに何も出ない。** 電源の操作には Bluetooth LE が必要で、対応は 2.0 だけです。Oyasumi のようなツールが邪魔をしていることもあります。

### Light Sync

**ヘッドセットに「PC が見つかりません」と出る。** SteamVR を起動してください。探しているのはドライバーなので、SpaceSync のウィンドウだけでは足りません。SteamVR が動いている場合は、両方が同じネットワークにあるか確認します。

**つながっているのに「ヘッドセットを待っています」と出る。** SteamVR にヘッドセットの位置が届いていません。かぶってストリーミングを始めてください。ヘッドセットが 2 台ある場合は、SpaceSync アプリを動かしているほうにストリーミングアプリがつながっているか確認します。

**ベースステーションを探し続ける。** 部屋をゆっくり見回し、コントローラーかトラッカーを 1 つオンにしておいてください。ないと SteamVR にはベースステーションの場所がわかりません。すぐ横の明るい照明に隠れていることもあります。

**「ベースステーションの配置が一致しません」。** SteamVR のルームセットアップをやり直してください。

**「ヘッドセットの SpaceSync のバージョンが違います」。** ヘッドセットをつないで更新をクリックします。

**「別の位置合わせプログラムが読み込まれています」。** LHSync がまだオンです。SteamVR のアドオンでオフにして、SteamVR を再起動してください。

**カメラを使用できない。** Pimax では Pimax Play を起動し、Windows のカメラの許可を確認します。ほかのヘッドセットでは SpaceSync アプリに理由が出ます。たいていは root 権限がないためです。

## Light Sync の仕組み

ベースステーションは赤外線レーザーで部屋をなぞっています。目には見えませんが、SLAM ヘッドセットのトラッキングカメラには見えます。露光時間のとても短い画像では、レーザーがカメラに当たるたびに、ベースステーションが小さな明るい点として写ります。

ヘッドセットの SpaceSync アプリがその点を見つけ、位置と時刻を PC に送ります。Pimax ではドライバーが直接カメラを読みます。2.0 は 1 台ごとに回転速度が違うので、点の現れるタイミングでどのステーションかがわかります。1.0 はすべて同じ速度で回るため、部屋の配置から割り出します。照明や反射はこのタイミングに合わないので、取り除かれます。

ベースステーションの場所は SteamVR がすでに知っています。カメラから見た方向とヘッドセットの SLAM の位置を合わせると、ドライバーは 2 つの空間の関係を計算できます。そこから先は HMD 主導と同じで、オフセットをすべての Lighthouse 機器に適用します。プレイ中もずっと測り続け、ステーションが見えないあいだは最後の位置合わせを保ちます。

カメラの画像は保存も送信もしません。ヘッドセットから出るのは点のデータだけで、暗号化され、ペアリングした PC にだけ届きます。

root 化が必要なのは、Android が通常のアプリにトラッキングカメラを使わせないためです。

Light Sync がオンのあいだ、ほかのモードと「ベースステーションを固定」はオフになります。**オフにする**を押すと、前に使っていたモードに戻ります。

カメラの読み取り方は [Galaxy XR](App%20Module/GalaxyXR) と [Quest Pro](App%20Module/Meta%20Quest%20Pro) のページにあります (英語)。ほかのヘッドセットを追加したい場合は [LightSyncReadme.md](LightSyncReadme.md) を見てください (英語)。

## ビルド

C++ ワークロード入りの Visual Studio (CMake と Ninja が付属)、Vulkan SDK、NSIS が必要です。

```
build.bat            構成、ビルド、コピー、インストーラー作成

build.bat nopack     ビルドとコピーのみ

build.bat clean      先にビルドフォルダーを空にする
```

バージョン番号は `build.bat` の上のほうにある `VERSION` の行で設定します。アプリ、`spacesync_driver.log`、インストーラーに表示されます。

インストーラーは `dev-resources\SpaceSync_Installer.exe` にできます。Git サブモジュールがなければ自動で取得します。

`build.bat` はヘッドセット用のアプリもビルドして、インストーラーに入れます。必要なものは [App Module/GalaxyXR](App%20Module/GalaxyXR) にあります。そのツールがなくてもインストーラーはできますが、ヘッドセットにアプリを入れることはできません。

Linux では `./build.sh` を実行します。そのままインストールするなら `./build.sh install` です。CMake、Ninja、GCC 13 以降、Vulkan のヘッダーとローダー、zlib、D-Bus が必要です。動作するのは SteamVR だけで、Pimax の Light Sync は使えません。

## クレジットとライセンス

* Nyabsi 氏: このフォークの土台である OpenVR SpaceOverride。

* pushrax (tach) 氏: OpenVR SpaceCalibrator、キャリブレーションの計算とドライバーフックのアイデア。

* bd_ 氏、ArcticFox8515 氏、hyblocker 氏: ヘッドトラッカーによる連続キャリブレーションが正しい道だと示してくれました。

* CreoleVR 氏: QuestLHSync と [LHSync](https://github.com/LHSync/LHSync)。ヘッドセットのカメラでベースステーションが見えることを示しました。Light Sync のスイープ平面の式もここから来ています (MIT)。

* YusufOzmen01 氏: 最初の Quest Pro 版、ベースステーション 1.0 対応、Linux 版。

* Loup Vaillant 氏: ヘッドセットと PC の通信を暗号化する Monocypher。

* フォント: Manrope と JetBrains Mono、どちらも SIL Open Font License。

ライセンスは AGPLv3 です。[LICENSE](LICENSE) を参照してください。元のプロジェクトの `1cc0583` までのコミットは MIT です。[LICENSE.MIT](LICENSE.MIT) を参照してください。
