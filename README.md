# DX12_NormalMapping

DirectX 12 で **法線マッピング (Normal Mapping)** を行うサンプルプログラムです。
レンガ模様の立方体と球を表示し、平行光源の Blinn-Phong ライティングに法線マップによる凹凸を加えます。

テクスチャ (アルベド・法線マップ) は起動時にプログラムで生成するため、外部の画像ファイルやライブラリは不要です。

## スクリーンショット

| 法線マップ ON | 法線マップ OFF (頂点法線のみ) |
| :---: | :---: |
| ![法線マップ ON](docs/normal_map_on.png) | ![法線マップ OFF](docs/normal_map_off.png) |
| 目地の溝やレンガの縁に陰影がつき、凹凸が感じられる | 同じテクスチャでも表面は平らに見える |

| 強度 2.0 (`↑` キー) | ワールド法線の可視化 (`3` キー) |
| :---: | :---: |
| ![法線の強度 2.0](docs/normal_map_strength2.png) | ![ワールド法線の可視化](docs/normals_view.png) |
| 法線マップの XY を 2 倍にして凹凸を強調 | レンガの縁で法線が傾き、色が変わる |

## 動作環境

| 項目 | 内容 |
| --- | --- |
| OS | Windows 10 / 11 (64bit) |
| IDE | Visual Studio 2026 (プラットフォームツールセット v145) |
| ワークロード | 「C++ によるデスクトップ開発」 |
| Windows SDK | 10.0 系 (インストール済みの最新版を使用) |
| GPU | Direct3D 12 対応 (機能レベル 11_0 以上)。見つからない場合は WARP で動作 |

## ビルドと実行

1. `DX12_NormalMapping.sln` を Visual Studio 2026 で開く
2. 構成 `Debug` または `Release`、プラットフォーム `x64` を選択
3. `F5` (デバッグ実行) または `Ctrl + F5` (デバッグなしで実行)

コマンドラインからビルドする場合 (Developer PowerShell for VS 2026):

```powershell
msbuild DX12_NormalMapping.sln /p:Configuration=Release /p:Platform=x64
```

実行ファイルは `bin\x64\<構成>\DX12_NormalMapping.exe` に出力されます。

シェーダーはビルド時に `fxc` (Shader Model 5.1) でコンパイルされ、バイトコードをヘッダー (`obj\x64\<構成>\NormalMapVS.h` / `NormalMapPS.h`) として exe に埋め込みます。そのため実行時に `.hlsl` / `.cso` ファイルは必要ありません。

## 操作方法

| 入力 | 動作 |
| --- | --- |
| `1` | 法線マップ ON |
| `2` | 法線マップ OFF (頂点法線のみ・比較用) |
| `3` | ワールド空間法線を色で可視化 |
| `Space` | 法線マップ ON / OFF 切り替え |
| `↑` / `↓` | 法線の強度を増減 (0.0 〜 3.0) |
| `P` | 回転の一時停止 / 再開 |
| `R` | カメラと強度をリセット |
| マウス左ドラッグ | カメラを回転 |
| マウスホイール | ズーム |
| `Esc` | 終了 |

現在のモード・強度・FPS はウィンドウタイトルに表示されます。

## 法線マッピングの仕組み

### 1. 頂点に接線 (Tangent) を持たせる

法線マップに格納されている法線は、面に沿った **接線空間 (Tangent Space)** の値です。
これをワールド空間に変換するため、各頂点に法線 `N` に加えて接線 `T` (テクスチャの +U 方向) を持たせます。

```cpp
struct Vertex {
    XMFLOAT3 position;
    XMFLOAT3 normal;
    XMFLOAT4 tangent; // xyz = 接線, w = 従法線の符号 (±1)
    XMFLOAT2 uv;
};
```

従法線 (Bitangent) `B` は頂点には持たせず、ピクセルシェーダーで `B = cross(N, T) * tangent.w` として再構築します。
`w` は UV がミラーされている場合などに向きを反転させるための符号です (`Geometry.cpp` で計算)。

### 2. ピクセルシェーダーで TBN 行列を作る

```hlsl
float3 N = normalize(input.normalWS);
float3 T = normalize(input.tangentWS.xyz - dot(input.tangentWS.xyz, N) * N); // Gram-Schmidt で直交化
float3 B = cross(N, T) * input.tangentWS.w;

float3 normalTS = gNormalMap.Sample(gSampler, input.uv).xyz * 2.0 - 1.0; // [0,1] -> [-1,1]
float3 normalWS = normalize(normalTS.x * T + normalTS.y * B + normalTS.z * N);
```

補間によって `N` と `T` の直交性が崩れるため、Gram-Schmidt 法で `T` を補正してから使います。
得られた `normalWS` でライティングを計算することで、ポリゴン数を増やさずに細かな凹凸の陰影が表現されます。

### 3. 法線マップの生成

`ProceduralTextures.cpp` でレンガの高さマップを作り、中央差分で勾配を求めて法線に変換しています。

```
n = normalize(-dh/du * k, -dh/dv * k, 1)
```

- 法線マップの軸は **X = +U, Y = +V (テクスチャの下方向), Z = 面の外側** です。
  シェーダー側の `B` も `dP/dv` (+V 方向) なので、Y の符号を反転する必要はありません。
  外部の法線マップ画像 (OpenGL 形式 = Y+ が上) を使う場合は、緑チャンネルの反転が必要になることがあります。
- ミップマップは、平均した法線を **再正規化** して作成しています。
- アルベドは `R8G8B8A8_UNORM_SRGB`、法線マップは `R8G8B8A8_UNORM` (リニア) で作成します。
  法線マップを sRGB で扱うと値がガンマ変換されて法線が歪むためです。

## プロジェクト構成

```
DX12_NormalMapping.sln
docs/                            README 用スクリーンショット
DX12_NormalMapping/
├── DX12_NormalMapping.vcxproj
├── DX12_NormalMapping.vcxproj.filters
├── src/
│   ├── main.cpp                 ウィンドウ作成とメッセージループ
│   ├── NormalMappingApp.h/.cpp  D3D12 の初期化・リソース作成・描画
│   ├── Geometry.h/.cpp          立方体・球の生成 (法線/接線付き)
│   └── ProceduralTextures.h/.cpp レンガのアルベド・法線マップ生成とミップマップ作成
└── shaders/
    ├── Common.hlsli             定数バッファと頂点入出力の定義
    ├── NormalMapVS.hlsl         頂点シェーダー
    └── NormalMapPS.hlsl         ピクセルシェーダー (TBN 変換 + Blinn-Phong)
```

## D3D12 の構成メモ

- スワップチェーン: `FLIP_DISCARD`、バックバッファ 2 枚。RTV は `R8G8B8A8_UNORM_SRGB` でガンマ補正
- ルートシグネチャ: `[0]` ルート CBV (b0)、`[1]` SRV テーブル (t0: アルベド, t1: 法線マップ)、静的サンプラー (異方性 8x, Wrap)
- 定数バッファ: アップロードヒープに「フレーム数 × オブジェクト数 × 256 バイト」を確保し、常時マップ
- 頂点/インデックスバッファ・テクスチャ: アップロードヒープ経由でデフォルトヒープへコピー
- フレーム同期: フレームごとのフェンス値で、使用中のコマンドアロケーターと定数バッファ領域を保護
- Debug ビルドでは D3D12 デバッグレイヤーを有効化 (「グラフィックス ツール」がインストールされている場合)
