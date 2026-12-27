# Mod_ItemHighlight
龍が如く8で、フィールドに落ちているアイテムを見やすくするModです。  

光点（拾い物）・アタッシュケース・金庫・コンテナ・ゴミ箱・おみくじなどの  
発光色やパーティクルを調整し、明るいハワイの街中でも見落としにくくしています。  

# スクリーンショット
| アタッシュケース | ゴミ箱・光点 |
| :---: | :---: |
| ![アタッシュケース](../docs/item_highlight_case.jpg) | ![ゴミ箱・光点](../docs/item_highlight_trash.jpg) |

# できること
* **3D モデルの発光強化**  
  金庫・コンテナ・ゴミ箱・おみくじ等（黄系）を白飛びしにくい濃いアンバーゴールド、  
  アタッシュケース・銀庫等（白系）を白い背景でも埋もれないネオンマゼンタで光らせます。  
  点滅の谷間でも完全に暗くならないよう最小輝度を引き上げています。  
  （色味は INI で自由に変更でき、バニラ色ベースに戻すこともできます）  

* **発光・エフェクトが無いアイテムへの補完**  
  バニラで 3D 発光が無いおみくじ・砂山にも発光を追加します。  
  また、パーティクルが無いアタッシュケース・ゴミ箱・車の下・砂穴等にも光点を追加し、  
  遠距離フェード距離を 3 倍（60m → 180m）に伸ばしています。  

* **パーティクルの見やすさ改善**  
  地面・海上の光点を 3 倍サイズにして少し浮かせ、草や段差に埋もれにくくしています。  
  アタッシュケースや金庫、おみくじの薄いキラキラは高密度な光点に差し替えているため、  
  拡散して薄くなることがなく、拾った瞬間に消え残りゼロで消えます。  
  （拾い物生成時だけ介入するので、戦闘やイベントのエフェクトには影響しません）  

# 設定（`ItemHighlight.ini`）
`ItemHighlight.asi` と同じフォルダの `ItemHighlight.ini` で色やサイズを微調整できます。  

| セクション | キー | 初期値 | 説明 |
|---|---|---|---|
| `General` | `Enable` | `1` | Mod の有効 / 無効 |
| `General` | `DebugLog` | `0` | `1` にすると `ItemHighlight.log` にログを出す |
| `ShaderHighlight` | `YellowBrightness` | `5.0` | 黄系（金庫・コンテナ・おみくじ等）の発光倍率 |
| `ShaderHighlight` | `WhiteBrightness` | `5.0` | 白系（アタッシュケース・銀庫等）の発光倍率 |
| `ShaderHighlight` | `BodyGlowStrength` | `1.00` | オブジェクト表面全体の発光強度 |
| `ShaderHighlight` | `RimExponent` | `1.6` | 輪郭光の広さ（小さいほど面全体が光る） |
| `ShaderHighlight` | `UseCustomTint` | `1` | `1` でカスタム色、`0` でバニラ色ベース |
| `ShaderHighlight` | `YellowTintR/G/B` | `1.00 / 0.52 / 0.00` | 黄系の発光色（濃いアンバーゴールド） |
| `ShaderHighlight` | `WhiteTintR/G/B` | `1.00 / 0.05 / 0.82` | 白系の発光色（ネオンマゼンタ。青系なら `0.00 / 0.45 / 1.00` 等） |
| `ShaderHighlight` | `MinGlowRatio` | `0.65` | 点滅の谷間でも維持する最小輝度比率 |
| `ShaderHighlight` | `PulsePeriodSec` | `0.90` | 明滅の周期（秒） |
| `Database` | `HighlightOmikujiAndSand` | `1` | おみくじ・砂山にも 3D 発光を追加 |
| `Database` | `AddSparkleToCasesAndHidden` | `1` | ケース・ゴミ箱・車の下・砂穴等にパーティクルを追加 |
| `Database` | `ExtendParticleFadeDistance` | `1` | 遠距離フェード距離の延長を有効化 |
| `Database` | `FadeDistanceScale` | `3.0` | フェード距離の倍率（`3.0` で約 180m） |
| `Particles` | `GroundDotParticleScale` | `3.0` | 地面・海上の光点サイズ倍率 |
| `Particles` | `GroundDotHeightOffset` | `0.12` | 地面の光点を浮かせる高さ（m） |
| `Particles` | `UseShinyDotForContainers` | `1` | `1` でケース・金庫・おみくじのキラキラを光点に差し替え |
| `Particles` | `ContainerDotScale` | `2.6` | 上記 `1` のときの光点サイズ倍率 |
| `Particles` | `ContainerDotHeightOffset` | `0.28` | 上記 `1` のときの浮かせ高さ（m） |
| `Particles` | `ContainerParticleScale` | `1.0` | 上記 `0` のときのバニラキラキラ倍率 |

# 導入・アンインストール
* `ItemHighlight.asi` と `ItemHighlight.ini` を `runtime\media` に置いてください（別途 ASI ローダーが必要）。  
* 元に戻すときは入れたファイル（`.asi` / `.ini` / `.log`）を消すだけです。  
  セーブデータには手を加えません。  
