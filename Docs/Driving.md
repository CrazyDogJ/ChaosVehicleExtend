# 车辆驾驶与质心

适用于 UE 5.8 的 `AModularVehicleClusterExtendPawn` 和 `UModularVehicleExtendComponent`。在角色或载具的服务器逻辑中验证座位、距离及权限后，再调用驾驶管理函数。它们是权威端函数，客户端直接调用不会发送 RPC。

## 选择驾驶方式

| 场景 | 服务器进入 | 输入来源 | 退出 |
|---|---|---|---|
| 玩家保留原角色 | `BeginDriverControl(Character, bDisableDriverInput)` | 驾驶玩家的车辆蓝图或角色转发 | `EndDriverControl(Character)` |
| AI 保留原角色 | `BeginDriverControl(NPC)` | 服务器上的 AI 逻辑 | `EndDriverControl(NPC)` |
| AI 直接控制车 | `AIController.Possess(Vehicle)` | 服务器上的 AI 逻辑 | `UnPossess` |
| 无人驾驶 | `BeginAutoDrive()` | 服务器上的车辆逻辑 | `EndAutoDrive()` |

- 使用 `IsVehicleControlOccupied` 判断驾驶位。无人驾驶也占用控制权，`GetDriverPawn` 在此模式下为空。直接 Possess 时该函数返回车辆。
- 检查 Begin 函数的返回值。切换之前先停止旧的输入源、结束旧驾驶。插件的 Begin 函数会拒绝抢占，外部直接调用引擎 Possess 前也应检查占用状态。
- `ForceEndDriverControl` 可在服务器上强制结束当前状态，也会解除直接 Possess。座位挂接、交互能力结束和下车位置由游戏处理。
- 角色失去控制器、结束游戏或驾驶关系失效时，插件会清理驾驶状态。客户端可用 `OnDriverChanged`、`OnDriverControlTypeChanged` 观察变化。远端没有对应的 Controller 时，通过 `GetDriverControlType` 判断。
- AI 逻辑按物理输入配置持续调用 `SetInputAxis1D`、`SetInputBool` 等，例如 Throttle、Steering、Brake 和 Handbrake。AI 保留原角色时，由游戏停止角色寻路并处理恢复。自动驾驶只提供控制权，不计算路径或车速。

## 在车辆蓝图使用 Enhanced Input

1. 确认项目使用 EnhancedPlayerInput 和 EnhancedInputComponent。车辆不要自动 Possess 玩家或 AI。
2. 在 Vehicle Extend Component 上可选配置 `DriverInputMappingContext`，优先级默认 100。留空可复用 LocalPlayer 当前的 IMC。插件只移除由本次驾驶添加的映射。
3. 在车辆蓝图绑定 IA 事件，按车辆的 InputConfig 写入模拟输入。按键释放和取消时清掉自行缓存的轴值。选择一个输入源，避免原角色和车辆同时写入同一控制量。
4. `bDisableDriverInput` 默认关闭。开启后，仅在本地车辆输入接入成功时停用原角色 Pawn 输入。已由其他逻辑禁用的角色不会被插件强行启用。
5. 车辆未被 Possess 时，用组件的 `GetDriverPlayerController` 获取玩家控制器。通过 `OnLocalDriverChanged` 管理本地摄像机或界面，参数为空时恢复。AI 和 AutoDrive 不触发该事件。

使用 Toggle 交互上车并禁用角色输入时，请在车辆或 PlayerController 保留一条下车输入路径。将 IA_Interact 的 Started 和 Completed / Canceled 转发给原角色 ASC 的同一 Input ID。若复用已经生效的 IMC，要避免将尚未松开的上车按键再次视作下车输入。

## 质心

使用 Cluster Union 局部坐标，单位为厘米。运行时在服务器调用以下函数。配置通过车辆组件复制，物理线程异步生效。

| 调用 | 行为 |
|---|---|
| `ResetCenterOfMass()` | 恢复 Automatic，由各端 Chaos 管理自然质心，默认使用此模式 |
| `SetCenterOfMassOffset((0,0,-18))` | 在自然质心下方 18 cm。使用服务器测得的基准，随配件重建更新，重复刷新不会累加 |
| `SetCenterOfMassOverride((0,0,-18))` | 将质心固定在车辆局部坐标 (0, 0, -18)，沿用旧 SetModularVehicleCOM 的绝对位置语义 |
| `RefreshCenterOfMass()` | 在本机重新应用当前配置并请求物理采样 |

等待 `HasVehicleCenterOfMass` 为真后读取 `GetVehicleCenterOfMass` 或 `GetVehicleCenterOfMassWorldSpace`。开启 `bDebugDrawCenterOfMass` 可以观察绿色基准、红色实际质心、黄色偏移线和质量。质心调整保留 Chaos 的总质量和惯量。
