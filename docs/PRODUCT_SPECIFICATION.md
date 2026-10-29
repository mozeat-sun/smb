# ZOO SMB 产品说明书

## 1. 概述

ZOO Soft Message Bus（SMB）是面向高性能、低耦合、跨节点消息交互场景设计的分布式消息总线产品。它以轻量化协议栈、灵活传输能力和服务发现机制为核心，支持在本地进程、同主机网络及跨网络节点之间进行主题发布、订阅、服务注册和实时消息交换。

该产品面向工业控制、边缘计算、车载与分布式监控等需要高可靠、可扩展、易接入的场景。SMB 不是单一的 TCP 组件，也不是仅用于日志流转的消息系统，而是一个兼顾消息路由、服务发现、QoS 评估、传输适配和运行态管理的统一通信中间件。

---

## 2. 产品定位

### 2.1 目标问题

在复杂分布式环境中，应用之间常遇到以下挑战：

- 组件间耦合过强，难以扩展和替换
- 不同传输链路（TCP/UDP/SHM）之间缺乏统一抽象
- 服务端点发现和注册依赖人工配置或静态路由
- 生产环境要求可靠性、时延和可观测性之间必须平衡
- 多角色节点（Publisher/Subscriber/Server/Client）需要统一的一致接口

### 2.2 解决方案

SMB 通过以下能力解决这些问题：

- 统一的消息总线抽象：提供发布/订阅、服务注册和发现等通用能力
- 多传输适配：支持 TCP、UDP、共享内存等底层通道
- 动态服务发现：以服务名、主题、地址、端口及传输能力进行注册与匹配
- 运行状态感知：维护服务在线状态、最后发现时间、广播间隔与角色属性
- 策略驱动：QoS 与域级策略能够在运行时和部署环境间保持兼容性

### 2.3 核心价值

- 降低系统集成复杂度
- 提高跨节点消息流转稳定性
- 支持柔性扩展和按需扩展节点规模
- 兼容多种部署环境与传输方式
- 提供可管理的服务元数据，便于可观测和运维

---

## 3. 典型应用场景

### 3.1 分布式事件总线

在多个模块、多个进程甚至多台主机之间，通过主题路由实现事件通知与状态同步，例如：

- 设备状态变更广播
- 传感器数据上报
- 运维告警发布
- 任务状态同步

### 3.2 服务发现与注册

SMB 将服务抽象为带有名称、主题、地址、端口、传输类型和在线状态的记录，支持：

- 服务自动注册
- 目标服务发现
- 同主机去重与地址匹配
- 广播周期性宣告

### 3.3 边缘控制网络

适用于网络边界清晰、节点可移动并需要较低部署负担的环境，例如：

- 工控现场总线衔接
- 工厂设备网关消息交换
- 车载域控制器间通信
- 基础设施监控网络中的状态同步

---

## 4. 产品能力

### 4.1 主题与消息模型

SMB 允许服务和节点围绕主题进行通信。消息中通常包括：

- 服务名称
- 主题/subject
- 地址和端口
- 传输类型（TCP/UDP/SHM）
- 在线状态与最后发现时间
- 广播周期信息

### 4.2 服务元数据模型

SMB 服务信息记录中关键字段包括：

- `service_type`：发现型、注册型、广播型
- `name`：服务名称
- `topic`：逻辑主题
- `address` / `port`：主通信端点
- `multicast_address` / `multicast_port`：组播入口
- `transport_type`：底层传输类型
- `host_fingerprint`：主机身份指纹
- `transport_capabilities`：传输能力位掩码
- `shm_endpoint`：共享内存端点
- `last_seen`：最后观察时间
- `is_online` / `is_server` / `is_publisher`：运行态标志
- `broadcast_interval_ms`：服务广播间隔

### 4.3 传输能力

SMB 识别以下传输能力位：

- `ZOO_SMB_SERVICE_CAPABILITY_SHM`
- `ZOO_SMB_SERVICE_CAPABILITY_TCP`
- `ZOO_SMB_SERVICE_CAPABILITY_UDP`

这样可以在服务匹配和路由决策中按能力进行选择，而不是仅依赖单一地址或端口。

### 4.4 运行态管理

系统支持：

- 服务注册与注销
- 在线状态维护
- 广播重发与续存管理
- 服务列表清理和对象销毁
- 发现记录、注册记录与广播记录的分流管理

---

## 5. 架构设计

### 5.1 总体架构

```mermaid
flowchart TD
    A[Application Layer\nPublisher / Subscriber / Client / Server] --> B[SMB Node Layer]
    B --> C[Core Layer\nBus / Router / Manager / Discovery]
    C --> D[QoS Layer\nPolicy / Compatibility / Reliability]
    C --> E[Transport Layer\nTCP / UDP / SHM]
    C --> F[Utility Layer\nConfig / Error / Buffer]
    G[Platform Layer\nThread / Socket / Memory / Timer / Log] --> E
    G --> F

    B --> H[Service Registry\nService Metadata]
    C --> H
    E --> I[Network / Shared Memory]
```

### 5.2 分层设计说明

#### 5.2.1 Node 层

实现角色特定行为，负责节点在总线中的角色扮演：

- 发布者
- 订阅者
- 客户端
- 服务端
- 订阅会话管理器

#### 5.2.2 Core 层

作为整套 SMB 的核心中枢，涵盖：

- 总线生命周期管理
- 路由引擎
- 服务发现与管理
- 消息帧封装与解析
- 事件反应器
- 传输管理器
- 规则管理
- 运行指标统计

#### 5.2.3 QoS 层

通过策略与兼容性评估保障消息质量：

- QoS 策略表达
- 兼容性评估
- 可靠性状态跟踪

#### 5.2.4 Transport 层

负责选取和适配底层通信方式：

- TCP
- UDP（单播/广播）
- SHM（共享内存）

运行时可以按网络条件、吞吐要求、低时延需求和部署环境选择最合适的传输模式。

#### 5.2.5 Utility / Platform 层

提供底层基础能力：

- 配置
- 错误码
- 环形缓冲
- 线程池
- socket
- 内存池
- 日志
- 定时器
- 通用工具

---

## 6. 关键流程

### 6.1 服务注册流程

```mermaid
sequenceDiagram
    participant App as 应用
    participant Node as SMB Node
    participant Core as Core Manager
    participant Registry as Service Registry

    App->>Node: 创建服务/启动监听
    Node->>Core: 注册服务信息
    Core->>Registry: 存储 name/topic/address/transport
    Registry-->>Core: 注册成功
    Core-->>Node: 返回服务句柄
    Node-->>App: 服务可用
```

### 6.2 服务发现流程

```mermaid
sequenceDiagram
    participant Client as Discovery Client
    participant Core as Discovery Engine
    participant Registry as Local Registry
    participant Network as Network / Peer Nodes

    Client->>Core: 查询目标主题或服务
    Core->>Registry: 检索本地记录
    Core->>Network: 广播/发起发现请求
    Network-->>Core: 返回服务声明
    Core->>Registry: 更新在线状态与时间戳
    Core-->>Client: 返回匹配结果
```

### 6.3 消息传输流程

```mermaid
flowchart LR
    A[Publisher] --> B[SMB Router]
    B --> C[QoS Policy Check]
    C --> D[Transport Selection]
    D --> E[TCP / UDP / SHM]
    E --> F[Subscriber / Service Consumer]
```

---

## 7. 非功能需求

### 7.1 性能

SMB 的设计目标包括：

- 低延迟消息分发
- 稳定的高吞吐能力
- 支持大规模节点接入
- 最小化协议处理开销

### 7.2 可靠性

- 服务状态可及时更新
- 离线事件可被感知
- 失败节点无需打断整体总线
- 传输层切换和重试策略可扩展

### 7.3 可扩展性

- 可通过新增传输端点扩展通信能力
- 可按部署域定制安全策略和运行约束
- 角色与消息模型可保持统一抽象

### 7.4 兼容性

系统支持按域配置切换不同策略实现，使用 `ZOO_DOMAIN_PROFILE` 等机制对不同场景进行策略选择，如：

- generic
- industrial
- automotive
- military

---

## 8. 安全与治理

SMB 在设计上具有以下治理特点：

- 清晰的三层职责边界：Node / Core / Transport
- 统一的服务元数据，便于审计和追踪
- 明确的加载和注册生命周期，避免资源泄漏
- 强制要求最小依赖和清晰的模块边界

在工程实践中，建议进一步强化：

- 服务鉴权与身份校验
- 传输加密与完整性校验
- 运行态监控和告警
- 配置一致性检查
- 关键节点的冗余设计

---

## 9. 关键抽象与接口

SMB 对外暴露的核心对象与能力主要包括：

- 服务元数据对象：`ZOO_SMB_SERVICE_STRUCT`
- 服务类型枚举：`ZOO_SMB_SERVICE_TYPE_ENUM`
- 服务创建：`zoo_smb_create_service()`
- 服务注册：`zoo_smb_register_service()`
- 服务注销：`zoo_smb_unregister_service()`
- 服务销毁：`zoo_smb_destroy_service()`

这些接口构成了 SMB 的基本服务编排能力，确保各模块在统一的数据模型上协作。

---

## 10. 产品边界

SMB 适合以下软件形态：

- 事件驱动型应用
- 分布式设备通信中间件
- 边缘节点通信层
- 高可靠消息总线基础设施

不适合作为大规模企业消息平台的全部替代方案时，需配合上层业务协调层、审计层和治理层来实现完整的全栈通信平台。

---

## 11. 版本演进建议

### V1.0 目标

- 稳定的服务注册、发现与注销机制
- 支持 TCP/UDP/SHM 多传输能力
- 可观测的服务元数据和在线状态
- 基础 QoS 与路由能力

### V2.0 扩展方向

- 更细粒度的可靠性和重试策略
- 更完备的安全认证能力
- 分布式拓扑感知和路由优化
- 更强的运维与监控埋点

### V3.0 目标愿景

- 面向域控制器、工业现场网络和车载网络的统一通信底座
- 支持更严苛的安全等级和实时性要求
- 形成稳定的开放消息总线生态

---

## 12. 总结

ZOO SMB 是一个以服务发现、消息路由、多传输适配和运行态管理为核心的分布式消息总线产品。它将底层网络通信抽象为统一的服务与主题模型，帮助系统在不同部署环境中快速构建可靠、扩展、可管理的应用间通信基础设施。

其价值在于：既保留底层通信灵活性，又通过服务元数据与总线架构形成可维护、可扩展、可演进的通信中间件能力。这使其不仅适用于消息传递场景，也适合服务发现、状态同步、事件驱动和边缘分布式协同等复杂应用场景。

---

## 13. 附录：关键术语

- SMB：Soft Message Bus
- Publisher：消息发布者
- Subscriber：消息订阅者
- Service Registry：服务注册表
- QoS：Quality of Service
- SHM：Shared Memory
- Transport Capability：传输能力位掩码
- Broadcast Interval：广播周期

