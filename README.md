# Mod_LikeADragon8
龍が如く8（Like a Dragon: Infinite Wealth）のMod置き場です。  

ゲームリンク  
https://store.steampowered.com/app/2072450  

# 公開中のMod
※3つのModはそれぞれ別々に入れられます。必要なものだけ入れて併用できます。

## Mod_RadioOverhaul
ゲーム内のラジオ・音楽プレイヤーの挙動を見直すModです。  
再生位置を記憶して続きから再生できるようになり、  
エリア移動・建物の出入り・マップ・アイテム入手・戦闘・簡易会話で途切れなくなります。  
メイン／サブクエストなどのイベント開始時は自動で一時停止します。  
また、ラジオ再生中の戦闘時は BGM・SE・ボイスの音量を自動で下げます。  
詳細は[こちら](./Mod_RadioOverhaul/README.md)に書いてます。  

## Mod_InstantQuickBattle
クイックバトル可能な雑魚敵（青アイコン）との戦闘を短縮するModです。  
敵にぶつかった瞬間にクイックバトルを自動で発動し、  
名乗りカットイン・開始待ち・殴り合い演出・勝利ポーズ待ちを飛ばしてすぐリザルトに行きます。  
ボス戦・ストーリー戦・格上の敵・桐生の応龍の極みには影響しません。  
詳細は[こちら](./Mod_InstantQuickBattle/README.md)に書いてます。  

![Mod_InstantQuickBattle 動作デモ](./docs/instant_quick_battle.gif)

## Mod_ItemHighlight
フィールドに落ちているアイテム（光点・アタッシュケース・金庫・コンテナ・おみくじ等）を見やすくするModです。  
3Dモデルの発光色を調整し、バニラで発光やエフェクトが無いアイテムにも追加しています。  
また、コンテナ系の薄いキラキラを高密度な光点に変えることで、  
白いハワイの背景でも見落としにくくしています。  
詳細は[こちら](./Mod_ItemHighlight/README.md)に書いてます。  

| アタッシュケース | ゴミ箱・光点 |
| :---: | :---: |
| ![Mod_ItemHighlight アタッシュケース](./docs/item_highlight_case.jpg) | ![Mod_ItemHighlight 光点](./docs/item_highlight_trash.jpg) |

# 導入方法
1. まずは ASI ローダーを用意してください。  
   [Ultimate ASI Loader (x64)](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) の `dinput8.dll`（64bit版）を、  
   ゲームの `runtime\media` フォルダ（`likeadragon8.exe` がある場所）に置きます。  
   すでに Shin Ryu Mod Manager / YakuzaParless などで ASI ローダーを導入済みなら、そのままで大丈夫です。  
   （`dinput8.dll` や `.asi` はたまにウイルスチェッカーに引っかかるっぽいので、何かあったら気にせず除外設定してください）  

2. [releases](https://github.com/yu-ituki/Mod_LikeADragon8/releases) から使いたい Mod の zip をダウンロードしてきてください。  

3. ゲームのインストールフォルダを開き、その中の `runtime\media` フォルダを開きます。  
   Steam のライブラリで `龍が如く8` を右クリック → 「管理」 → 「ローカルファイルを閲覧」で開けます。  

4. zip の中身（`.asi` と `.ini`）を `runtime\media` フォルダ直下に展開してください。  

基本的にはそれだけで動きます。  
外したいときは入れた `.asi` と `.ini` を消すだけで元に戻ります。  

## 対応バージョンについて
Steam 版 `likeadragon8.exe`（Windows 64bit）向けです。  
フック先のバイト列を照合しているので、アプデ等で中身が変わっていた場合は該当箇所をスキップします。  

# ビルド手順
## 開発環境
* Windows 10/11 (x64)
* Visual Studio 2022（または 2019 / Build Tools for Visual Studio）の C++ ビルドツール

## ビルド手順
* ルートの `build_all.bat` を叩くと、3つの Mod がまとめて各フォルダ内にビルドされます。  
* 個別にビルドしたい場合は、各フォルダの `build.bat` を実行してください。  
* できた `.asi` と同フォルダの `.ini` を `runtime\media` にコピーすれば動きます。  

# その他
その他不明点があれば[こちら](https://x.com/ituki_yu)に質問してきてください。  

# ライセンスと免責
MITライセンスです。  
あと何も責任は取りません。  
