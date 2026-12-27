# Mod_InstantQuickBattle
龍が如く8で、クイックバトル可能な雑魚敵（青アイコン）との戦闘を短縮するModです。  

元の状態だと、L2 を押してから殴り合い演出や前後のカメラ演出で 10 秒ほどかかります。  
このModを入れると、敵にぶつかった瞬間に自動でクイックバトルを発動し、  
名乗りカットイン・乱闘演出・勝利ポーズ待ちを飛ばしてすぐリザルト画面に入ります。  

# 動作デモ
![Mod_InstantQuickBattle 動作デモ](../docs/instant_quick_battle.gif)

# できること
* **クイックバトルの自動発動**  
  ゲーム側がクイックバトル可能と判定した敵なら、L2 を押さずに自動で発動します。  
  ボス戦・ストーリー戦・格上の敵・桐生の応龍の極みには反応しません。  

* **前後演出のスキップ**  
  敵・味方の配置やバトル UI、モデルの読み込みが終わったタイミングで  
  名乗りカットイン待ち → クイックバトル演出 → 撃破後硬直 → 勝利ポーズ5秒待ちを飛ばします。  

* **報酬や敵消滅はそのまま正常処理**  
  戦闘自体を消すのではなくゲーム本体のクイックバトル一括撃破処理を通しているため、  
  経験値・ジョブ経験値・ドロップ・絆・スジモン登録・エンカウント敵の消滅はすべて正常に動きます。  

# 設定（`InstantQuickBattle.ini`）
`InstantQuickBattle.asi` と同じフォルダの `InstantQuickBattle.ini` で段階ごとに ON/OFF できます。  

| キー | 初期値 | 説明 |
|---|---|---|
| `Enable` | `1` | Mod の有効 / 無効 |
| `AutoTriggerQuickBattle` | `1` | 対象敵との戦闘開始時に自動でクイックバトルを発動 |
| `SkipQuickBattleCutscene` | `1` | クイックバトルの開始待ち・乱闘演出を飛ばして即撃破 |
| `SkipBattleStartIntro` | `1` | 戦闘開始前の待機タイマーを短縮 |
| `SkipEnemyIntroCutIn` | `1` | 敵の名乗りカットイン待ちをスキップ |
| `SkipPostKillAndVictory` | `1` | 撃破後の硬直と勝利ポーズ 5 秒待ちをスキップ |
| `DebugLog` | `0` | `1` にすると経過ログを `InstantQuickBattle.log` に出す |

# 導入・アンインストール
* `InstantQuickBattle.asi` と `InstantQuickBattle.ini` を `runtime\media` に置いてください（別途 ASI ローダーが必要）。  
* 元に戻すときは入れたファイル（`.asi` / `.ini` / `.log`）を消すだけです。  
  セーブデータには手を加えません。  
