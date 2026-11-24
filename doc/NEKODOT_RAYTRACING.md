# Nekodot 硬件光线追踪（Vulkan Inline Ray Tracing）使用与着色器规范

本文档说明 Nekodot 基于 Vulkan `VK_KHR_ray_query` + `bufferDeviceAddress` 实现的**硬件光追阴影（RT Shadows）**与**硬件光追反射（RT Reflections）**的配置方式、逐光源/逐物体控制规则，以及**自定义 Shader 材质的 Uniform 命名规范**。

---

## 1. 运行要求

- 渲染后端：**Forward+**（Vulkan）。
- 硬件特性：GPU 与驱动需支持 `VK_KHR_acceleration_structure`、`VK_KHR_ray_query` 与 `VK_KHR_buffer_device_address`（如 NVIDIA RTX / AMD RDNA2+ / Intel Arc 等）。
- 不支持的设备上会自动跳过光追初始化，安全回退到传统 ShadowMap / IBL / SSR 管线。

---

## 2. 项目设置（Project Settings）

所有开关位于 **Project Settings → Rendering → Raytracing**（需开启 Advanced Settings）：

### 全局总开关与光追代理场景简化（RT Proxy Scene）
| 设置项 | 默认值 | 说明 |
| :--- | :--- | :--- |
| `rendering/raytracing/enabled` | `true` | 硬件光追总开关 |
| `rendering/raytracing/scene/lod_simplification` | `2 (Reflections GI & Distant Shadows)` | 光追代理几何 LOD 简化策略：`0`=全部 LOD0；`1`=仅反射/GI 用 Proxy LOD；`2`=反射/GI 及超距阴影用 Proxy LOD（默认，近处阴影保持精确轮廓）；`3`=全部通道使用 Proxy LOD |
| `rendering/raytracing/scene/proxy_lod_bias` | `0.5` | Proxy BLAS 在 Godot 网格自带 `Mesh::Surface::LOD` 中的降级强度（`0.0`=最细 LOD，`1.0`=最粗 LOD；小于等于 64 面的简单网格不降级，且保底不低于 12 面） |
| `rendering/raytracing/scene/shadow_lod0_distance` | `25.0` | 在模式 `2` 下，超过该距离（米）的阴影投射体改用 Proxy LOD 建 BLAS |
| `rendering/raytracing/scene/min_proxy_size` | `0.25` | 反射/GI 代理场景的最小包围盒对角线尺寸（米），自动剔除细小碎片/装饰物进入反射与 GI（不影响阴影投射；设为 `0.0` 关闭过滤） |
| `rendering/raytracing/scene/max_dynamic_mesh_distance` | `40.0` | 动态蒙皮/BlendShape 每帧重建变形 BLAS 的最大相机距离（米）；超距后已缓存动态 BLAS 冻结复用，新对象回退至静态 Proxy BLAS，避免远处人群拖垮 BVH 重建 |
| `rendering/raytracing/scene/max_instances` | `16384` | 单帧 TLAS 实例总数硬上限，防止海量实例化场景超出预算 |

### 光追阴影（RT Shadows）
| 设置项 | 默认值 | 说明 |
| :--- | :--- | :--- |
| `rendering/raytracing/shadows/enabled` | `true` | 启用 RT 阴影子系统 |
| `rendering/raytracing/shadows/default_mode` | `0 (Per-Light Opt-In)` | `0` = 仅开启设为 `Enabled` 的光源；`1` = 所有投射阴影的光源默认启用 |
| `rendering/raytracing/shadows/colored_translucent_shadows` | `true` | 多层彩色半透明透射阴影（如彩绘玻璃） |
| `rendering/raytracing/shadows/max_translucent_bounces` | `8` | 单条阴影射线最多穿透的半透明层数（1~32） |
| `rendering/raytracing/shadows/soft_shadow_samples` | `1` | 软阴影每像素采样数（1~8，配合 SVGF 时空降噪） |
| `rendering/raytracing/shadows/max_lights` | `4` | 单帧最多同时走 RT 阴影的光源数（1~8） |
| `rendering/raytracing/shadows/normal_bias` | `0.004` | 阴影射线起点法线偏移 |
| `rendering/raytracing/shadows/max_multimesh_instances` | `8192` | 单个 `MultiMesh` 进入 TLAS 的最大实例数上限 |
| `rendering/raytracing/shadows/volumetric_fog` | `true` | 开启后，启用 RT 阴影的光源在渲染内建体积雾（Volumetric Fog）时直接通过硬件光追追踪遮挡与彩色半透明透射（支持彩色玻璃丁达尔光柱，并与地面 RT 阴影精确对齐） |

### 光追反射（RT Reflections）
| 设置项 | 默认值 | 说明 |
| :--- | :--- | :--- |
| `rendering/raytracing/reflections/enabled` | `false` | 启用 RT 反射子系统 |
| `rendering/raytracing/reflections/default_mode` | `0 (Per-Object Opt-In)` | `0` = 仅开启设为 `Enabled` 的物体；`1` = 所有不透明物体默认启用 |
| `rendering/raytracing/reflections/max_roughness` | `0.75` | 追踪 RT 反射的最大粗糙度，接近该值时平滑淡出回退至 IBL / Probe |
| `rendering/raytracing/reflections/max_distance` | `100.0` | 反射射线最大追踪距离，同时决定相机周围视锥外几何体的收集半径 |
| `rendering/raytracing/reflections/normal_bias` | `0.01` | 反射射线起点法线偏移 |
| `rendering/raytracing/reflections/half_resolution` | `false` | 半分辨率追踪与降噪（性能优先模式） |
| `rendering/raytracing/reflections/raytraced_hit_shadows` | `true` | 在反射命中点发射二次硬阴影射线，使阴影呈现在反射画面中 |
| `rendering/raytracing/reflections/hybrid_ssr` | `false` | 混合 SSR + RT 模式（需在 `Environment` 中同时开启 `ssr_enabled`）：屏幕内 SSR 稳定命中区域直接跳过 RT 射线并保留完整着色结果（含自定义 Shader 颜色），屏幕边缘淡出/屏幕外/背面遮挡处由 RT 反射无缝补洞 |

---

## 3. 逐光源 / 逐物体控制规则（`Auto` / `Enabled` / `Disabled`）

- 光源属性：`Light3D.shadow_raytraced_mode`
- 物体属性：`GeometryInstance3D.raytraced_reflection_mode`（位于 Inspector 的 **Geometry** 分组）

两者均遵循统一的真值表：

| 节点 / 光源设置 | `default_mode = Opt-In`（默认） | `default_mode = All` |
| :--- | :--- | :--- |
| **`Auto`**（默认） | **关闭**（走传统管线） | **开启**（走光追管线） |
| **`Enabled`** | **开启**（强制走光追） | **开启**（强制走光追） |
| **`Disabled`** | **关闭**（强制走传统） | **关闭**（强制走传统） |

### 半透明物体（如水面、玻璃）开启 RT 反射
- 将半透明 `GeometryInstance3D` 的 **`raytraced_reflection_mode` 设为 `Enabled`** 即可直接进入独立的半透明 RT 反射通道，**无需修改水面 Shader 的 `render_mode`**。
- 若半透明材质本身已开启 `transparent_ssr`（StandardMaterial3D 属性或 `render_mode transparent_ssr;`），在 `Auto` 模式下也会自动升级为半透明 RT 反射；若想强制禁用，将节点设为 `Disabled` 即可。
- **注意**：半透明物体需写入深度（默认 `depth_draw_opaque` 或 `depth_draw_always` 均可；不要设置 `render_mode depth_draw_never;`），才能在半透明 Pre-Pass 中记录精确的表面深度与波纹法线。

---

## 4. 自定义 Shader 材质规范（重要）

Nekodot 的光追使用 **Inline Ray Query（单一 Compute Shader 追踪）**，射线命中三角面时**不会执行**被命中材质的自定义 `fragment()` 或 `light()` 代码，而是由引擎在 CPU 端（`MaterialStorage::material_get_rt_data()`）按 **StandardMaterial3D 的标准 Uniform 命名**静态提取材质参数，再在 GPU 端统一求值：

```glsl
hit_albedo   = albedo * texture_albedo(uv * uv1_scale.xy + uv1_offset.xy) * instance_color [* vertex_color];
hit_rough    = roughness * texture_roughness(...).g;
hit_emission = emission * emission_energy + texture_emission(...).rgb * emission_energy;
```

### 4.1 引擎识别的标准 Uniform 列表

如果希望自定义 `ShaderMaterial` 在 **RT 阴影（Alpha 镂空 / 彩色透射）** 与 **RT 反射（命中点颜色 / 粗糙度 / 自发光）** 中表现一致，请遵循以下命名规范：

| Uniform 名称 | 建议声明类型 | 作用 | 未定义时的默认值 |
| :--- | :--- | :--- | :--- |
| `albedo` | `uniform vec4 albedo : source_color = vec4(1.0);` | 基础色与透明度（会自动做 sRGB → Linear 转换） | `Color(1, 1, 1, 1)`（纯白） |
| `texture_albedo` | `uniform sampler2D texture_albedo : source_color;` | 主颜色贴图（RGB 乘入 Albedo，A 用于 Alpha Scissor 与半透明透射） | 无贴图 |
| `roughness` | `uniform float roughness : hint_range(0.0, 1.0) = 1.0;` | 反射命中点的粗糙度 | `1.0` |
| `texture_roughness` | `uniform sampler2D texture_roughness;` | 粗糙度贴图（读取 `.g` 通道并与 `roughness` 相乘） | 无贴图 |
| `metallic` | `uniform float metallic : hint_range(0.0, 1.0) = 0.0;` | 反射命中点的金属度 | `0.0` |
| `emission` | `uniform vec4 emission : source_color = vec4(0.0);` | 反射命中点的自发光颜色（sRGB → Linear） | `Color(0, 0, 0, 0)` |
| `emission_energy` | `uniform float emission_energy = 1.0;` | 自发光强度倍率 | `1.0` |
| `texture_emission` | `uniform sampler2D texture_emission : source_color;` | 自发光贴图（叠加模式） | 无贴图 |
| `uv1_scale` | `uniform vec3 uv1_scale = vec3(1.0);` | UV1 缩放（取 `.xy`） | `(1, 1, 1)` |
| `uv1_offset` | `uniform vec3 uv1_offset = vec3(0.0);` | UV1 偏移（取 `.xy`） | `(0, 0, 0)` |
| `alpha_scissor_threshold` | `uniform float alpha_scissor_threshold = 0.5;` | Alpha 镂空阈值（需同时在 Shader 中使用 `ALPHA_SCISSOR_THRESHOLD`） | `0.5` |
| `shadow_transmittance` | `uniform float shadow_transmittance = 1.0;` | 彩色半透明阴影透射倍率（可选扩展参数） | `1.0` |

> **贴图类型要求**：`texture_albedo`、`texture_roughness`、`texture_emission` 必须为普通 2D 纹理（`TEXTURE_TYPE_2D`）。

### 4.2 常见自定义 Shader 适配示例

#### A. 镂空植被 / 铁丝网（Alpha Scissor，同时适配 RT 阴影与 RT 反射）
```glsl
shader_type spatial;
render_mode cull_disabled;

uniform vec4 albedo : source_color = vec4(1.0);
uniform sampler2D texture_albedo : source_color, filter_linear_mipmap;
uniform float alpha_scissor_threshold : hint_range(0.0, 1.0) = 0.5;
uniform float roughness : hint_range(0.0, 1.0) = 0.8;

void fragment() {
	vec4 tex = texture(texture_albedo, UV) * albedo;
	ALBEDO = tex.rgb;
	ALPHA = tex.a;
	ALPHA_SCISSOR_THRESHOLD = alpha_scissor_threshold;
	ROUGHNESS = roughness;
}
```

#### B. 程序化着色材质（如地形混合、风格化渐变、无单一 Albedo 贴图）
如果 `fragment()` 通过噪声、高度或 Splatmap 程序化计算颜色，RT 反射无法执行这些逻辑；若不声明 `albedo`，反射命中时会默认变成白色。只需声明一个代表色 `albedo` 供光追读取即可（即使 `fragment()` 不直接使用它，或用作整体色调）：
```glsl
shader_type spatial;

// 供 RT 反射在二次命中时读取的代表色（例如草地/岩壁主色调）
uniform vec4 albedo : source_color = vec4(0.28, 0.42, 0.22, 1.0);
uniform float roughness = 0.85;
```

#### C. 反射用自定义水面 Shader
水面作为**反射接收面**时，其自身深度、波纹法线（`NORMAL_MAP` / `NORMAL`）和粗糙度（`ROUGHNESS`）会通过专用 Pre-Pass 精确光栅化，因此**完全支持任意自定义水面波纹、菲涅尔与屏幕空间折射**：
```glsl
shader_type spatial;
render_mode blend_mix, cull_disabled; // 注意：不要使用 depth_draw_never

void fragment() {
	// 自由编写波纹法线、折射、深度雾化等逻辑
	NORMAL_MAP = compute_water_ripple_normal(UV, TIME);
	ALBEDO = vec3(0.04, 0.16, 0.22);
	ROUGHNESS = 0.03;
	METALLIC = 0.0;
	ALPHA = 0.6;
}
```
在场景中选中该水面节点，将 **Geometry → Raytraced Reflection Mode** 设为 **`Enabled`** 即可。
> 说明：未声明 `albedo` / `texture_albedo` 的自定义半透明 Shader，在被**其它镜面**的二次反射射线命中时会自动按完全透明处理，避免在镜子中变成白色实心片。

---

## 5. 光追代理场景调试视图（Viewport Debug Draw）

在编辑器 3D 视口左上角 **Perspective → Display Advanced**（或运行时通过 `Viewport.debug_draw`）提供两个专用调试视图，直接向 `HWRTScene` TLAS 发射主相机射线，实时检查反射/GI 所看到的简化代理场景（即使当前关闭了 RT 阴影/反射也可以直接查看）：

1. **`Ray Tracing Scene (Albedo)`**（`Viewport.DEBUG_DRAW_RT_SCENE`）：
   - 实时显示引擎静态提取后的 RT 材质 Albedo、自发光、半透明叠层，以及 BVH 实际三角面线框。
   - 适合快速核查：自定义 Shader 的 `albedo` / `texture_albedo` 命名是否生效、哪些细小物体已被 `min_proxy_size` 剔除、以及网格降级后的轮廓精度。
2. **`Ray Tracing Scene (LOD / Type)`**（`Viewport.DEBUG_DRAW_RT_SCENE_LOD`）：
   - 按 BLAS 简化与几何类型着色并叠加三角面线框：
     - **绿色**：已降级的 **Proxy LOD** BLAS（`lod_index > 0`）
     - **蓝色**：全精度 **LOD 0** 静态 BLAS（无多级 LOD 或 `<= 64` 面简单网格，或关闭了 LOD 简化）
     - **橙色**：**动态变形 BLAS**（活跃中的蒙皮/BlendShape）
     - **品红色**：**半透明 / Alpha Scissor** 非不透明光追实例
     - **深色背景**：未命中 / 已被 `min_proxy_size` 或 `max_distance` 剔除的区域

---

## 6. 硬件光追环境光遮蔽（RTAO）

RTAO 基于共享 `HWRTScene` 加速结构与 `VK_KHR_ray_query` 内联光追实现，用于在支持光追的显卡上无缝替代屏幕空间 SSAO，彻底消除屏幕边缘衰减与前景假黑晕（Haloing），并提供真实的近景接触阴影。

### 6.1 触发与参数复用规则

- **仅在场景 `Environment.ssao_enabled = true` 时生效**，且需同时开启 `rendering/raytracing/enabled` 与 `rendering/raytracing/ao/enabled`。
- 开启后会自动跳过软件 SSAO 计算，直接复写 Forward+ 的 `ao_buffer`（并完全兼容编辑器视口调试视图 **Display SSAO**）。
- 直接复用 `Environment` 的以下 SSAO 参数：
  - `ssao_radius`：光追最大遮挡半径（带 `smoothstep` 平滑距离衰减）；
  - `ssao_intensity` & `ssao_power`：遮挡强度与对比度曲线（在降噪后的全分辨率 Resolve 阶段实时应用，调节零拖影）；
  - `ssao_horizon`：最小仰角偏置，防止低模曲面自身误遮挡；
  - `ssao_light_affect` & `ssao_ao_channel_affect`：直接光照与材质 AO 通道混合权重。
- 在 `shadow_lod0_distance` 范围内使用 **LOD 0** 精确网格（独立 Mask `HWRT_MASK_OPAQUE_AO`），避免简化代理网格在曲面上产生虚假自遮挡，同时支持非投影不透明物体、小道具、动态蒙皮/BlendShape、MultiMesh 以及 Alpha Scissor 透贴植被。

### 6.2 `ProjectSettings` 配置项（`rendering/raytracing/ao/*`）

| 参数 | 默认值 | 说明 |
|---|---|---|
| `rendering/raytracing/ao/enabled` | `false` | 启用硬件 RTAO（仅当 `Environment.ssao_enabled = true` 时替换 SSAO） |
| `rendering/raytracing/ao/samples_per_pixel` | `2` | 每像素余弦半球采样射线数（1~8） |
| `rendering/raytracing/ao/half_resolution` | `true` | 半分辨率追踪与降噪 + 全分辨率联合双边上采样（关闭则全分辨率追踪） |
| `rendering/raytracing/ao/normal_bias` | `0.0008` | 射线起点沿法线偏移系数（自动钳制上限并辅以视线方向微回退，防止紧贴接触面穿透漏光） |
| `rendering/raytracing/ao/falloff` | `1.0` | 距离衰减指数（`pow(1 - (t/R)^2, falloff)`；`0.0` 为纯物理实心遮挡，越小越扎实，越大越柔和） |
| `rendering/raytracing/ao/bent_normals` | `true` | 启用光追弯曲法线（零额外射线），驱动方向性天空 IBL 与 GI 采样，呈现类似 CapsuleAO 的立体方向感 |
| `rendering/raytracing/ao/specular_occlusion` | `true` | 启用基于 Bent Normal 锥体求交的物理镜面遮挡，消除墙角与球底光滑/金属表面的虚假天光泛亮 |
| `rendering/raytracing/ao/alpha_test` | `true` | 对 Alpha Scissor 材质（树叶/栅栏）进行精确透贴测试 |
| `rendering/raytracing/ao/denoise_iterations` | `3` | SVGF 方差引导 À-Trous 滤波迭代次数（0~5） |

---

## 7. 硬件光追全局光照（ReSTIR GI + SHaRC 多弹射缓存 + ReBLUR 双时域降噪）

RTGI（Phase 4）是一套完全独立于体素化的硬件实时全局光照管线，直接基于共享 `HWRTScene`（含代理 LOD 简化、蒙皮/BlendShape 动态网格、MultiMesh 与完整 PBR / glTF ORM 无绑定材质，支持最多 `512` 张纹理）运行，支持**真实漫反射溢色（Color Bleeding）、小面积自发光网格与窄天窗高效率重要性采样、方向性 SH L1 法线贴图细节保留**以及 **SHaRC 世界空间级联哈希多弹射缓存**。

### 7.1 架构与管线特性

- **激活与互斥规则**：
  - 由 `rendering/raytracing/gi/enabled` 与 `rendering/raytracing/gi/activation_mode` 控制：
    - `0: Always`：开启即对所有 3D 场景生效；
    - `1: Replace DynamicGI (HDDAGI)`：仅当场景 `Environment.hddagi_enabled = true` 时自动替换，无光追硬件自动回退软件 HDDAGI。
  - **RTGI 激活时自动屏蔽跳过其他动态 GI 方案**（HDDAGI CPU 剔除与体素化 / HDDAGI Screen Probes / VoxelGI / SSIL），避免重复开销与过曝；已烘焙 `LightmapGI` 表面保持原有烘焙结果。
  - **与 RTAO 完全独立**：RTAO 的开关、半径与强度完全由用户自行控制，RTGI 不干预 RTAO。
- **无漂移采样 + ReSTIR GI 时空蓄水池重采样**：
  - 主候选追踪采用 **Burley (2020) Hash-based Owen-Scrambled 2D Sobol** 采样器，每像素独立随机化消除全屏相位平移“流动感”，并将候选样本写入每像素 48 字节的 `GIReservoir`；
  - **ReSTIR Temporal** 通过 2×2 几何最佳匹配整数重投影复用上一帧蓄水池（上限 `M = 20`），不插值蓄水池几何信息；
  - **ReSTIR Spatial** 向 4 个旋转邻域像素借用高权重样本（对表面命中点做立体角雅可比校正，对远方天空方向直接 `J = 1` 复用），并在最终选中邻域样本时发射单条快速不透明可见性校验射线，杜绝穿墙/穿柱漏光，让单条光线在窄天窗与小光源场景下等效数十条重要性采样光线。
- **SHaRC 世界空间级联哈希多弹射缓存（`multi_bounce = SHaRC World Cache`）**：
  - 每帧以 `1/4 × 1/4`（1/16 像素）抖动稀疏网格执行 2 跳路径追踪，将世界空间间接辐照度写入 65536 槽位的级联哈希表（按距相机距离自动分级缩放体素尺寸，按 6 轴法线方向隔离避免薄墙漏光，预热后平稳 EMA 收敛，120 帧未命中自动回收，严格能量守恒防发散）；
  - 主 GI 追踪命中点以 `O(1)` 查表直接获得屏幕外及相机背后的无限多弹射能量。
- **ReBLUR 风格双时域 SH L1 降噪 + 全分辨率联合双边上采样**：
  - `Pre-Temporal`（半分辨率精确像素中心对齐 + 萤火虫抑制 + 宽松防拖影护栏）→ **命中距离自适应 Fine-to-Coarse À-Trous**（近景接触缝隙收紧核半径、远景弹射平滑去噪）→ **`Post-Stabilize`（Post-À-Trous 二级时域稳定化，彻底消除低频云团流动）** → 全分辨率 2×2 联合双边上采样与正则化非负 SH L1 方向调制。
- **调试视图**：直接兼容编辑器视口的 **GI Buffer**（`VIEWPORT_DEBUG_DRAW_GI_BUFFER`），可单独预览纯 RTGI 漫反射间接光画面。

### 7.2 `ProjectSettings` 配置项（`rendering/raytracing/gi/*`）

| 参数 | 默认值 | 说明 |
|---|---|---|
| `rendering/raytracing/gi/enabled` | `false` | 启用硬件 RTGI |
| `rendering/raytracing/gi/activation_mode` | `0 (Always)` | `Always` 独立生效 / `Replace DynamicGI (HDDAGI)` 替换 DynamicGI 并自动回退 |
| `rendering/raytracing/gi/samples_per_pixel` | `1` | 每像素每帧余弦半球间接光射线数（1~4） |
| `rendering/raytracing/gi/half_resolution` | `true` | 半分辨率追踪与降噪 + 全分辨率联合双边上采样 |
| `rendering/raytracing/gi/max_distance` | `40.0` | 最大间接光追踪距离（米），未命中回退 Sky / Ambient 环境光 |
| `rendering/raytracing/gi/energy` | `1.0` | 间接漫反射 GI 能量倍率 |
| `rendering/raytracing/gi/normal_bias` | `0.004` | 射线起点偏移系数（含接触钳制与视线回退防自相交） |
| `rendering/raytracing/gi/raytraced_hit_shadows` | `true` | 命中点对光源补追阴影射线，确保封闭室内零室外太阳漏光 |
| `rendering/raytracing/gi/multi_bounce` | `2 (SHaRC World Cache)` | `0: Off (Single Bounce)` / `1: Screen-Space Feedback` / `2: SHaRC World Cache` |
| `rendering/raytracing/gi/bounce_energy` | `0.85` | 多弹射能量保留系数（防纯白封闭空间能量发散） |
| `rendering/raytracing/gi/sharc_cell_size` | `0.35` | SHaRC 世界空间哈希网格基础尺寸（米） |
| `rendering/raytracing/gi/denoise_iterations` | `4` | SH L1 SVGF À-Trous 滤波迭代次数（0~5） |
| `rendering/raytracing/gi/firefly_clamp` | `10.0` | 萤火虫高亮噪点抑制阈值 |

---

## 8. 已知架构边界与注意事项

1. **几何体支持范围**：
   - 支持静态 `MeshInstance3D`、蒙皮/BlendShape 动态 `MeshInstance3D`（自动每帧更新动态 BLAS）以及 3D `MultiMeshInstance3D`（共享 BLAS + 逐实例变换与颜色）。
   - **不支持自定义 `vertex()` 着色器顶点动画（WPO）**：例如草地/树叶通过 Shader `vertex()` 实现的风吹晃动，其形变仅存在于光栅化顶点阶段，未写回 BLAS 顶点缓冲，因此光追阴影和反射仍使用静止网格几何（这与 UE5 Lumen / 多数实时光追管线的标准一致；若需要动画物体参与光追形变，请使用骨骼蒙皮或 BlendShape）。
2. **自定义光照模型**：
   - 反射命中点统一使用标准 PBR（Lambert + GGX 直接光 + 天空 Octmap IBL + 自发光）着色，不执行自定义 `light()` 函数（如赛璐璐色阶光照）。
3. **非投影自发光物体**：
   - 即使 `cast_shadow = Off`，只要处于反射 `max_distance` 范围内，该物体仍会进入反射 TLAS（但不进入阴影 Mask），因此可以正常出现在镜面和水面反射中且不产生虚假阴影。
