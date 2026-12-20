# ZOO SMB 用户开发手册

## 1. 手册目标与适用人群

本手册面向首次接入或二次开发 ZOO SMB（Soft Message Bus）的工程师，帮助你快速完成：

- 本地环境准备与源码构建
- 示例运行与基础验证
- 服务注册/发现相关接口接入
- 常见问题排查与工程实践

适用角色：

- 应用开发工程师（Publisher/Subscriber/Client/Server）
- 平台集成工程师（构建、打包、部署）
- 测试与质量工程师（回归与质量门禁）

---

## 2. 快速认知

ZOO SMB 是一个分层消息总线内核，核心关注：

- 主题通信（pub/sub）
- 服务注册与发现
- 多传输适配（TCP/UDP/SHM）
- 运行态管理（在线状态、广播、生命周期）

建议先阅读：

- [ARCHITECTURE_DESIGN_SPECIFICATION.md](/Users/mozeat/workspace/smb/docs/architecture/ARCHITECTURE_DESIGN_SPECIFICATION.md)
- [PRODUCT_SPECIFICATION.md](/Users/mozeat/workspace/smb/docs/PRODUCT_SPECIFICATION.md)
- [README.md](/Users/mozeat/workspace/smb/README.md)

---

## 3. 目录结构与关键路径

- 头文件目录：[`include/`](/Users/mozeat/workspace/smb/include)
- 实现目录：[`src/`](/Users/mozeat/workspace/smb/src)
- 测试目录：[`tests/`](/Users/mozeat/workspace/smb/tests)
- 示例目录：[`examples/`](/Users/mozeat/workspace/smb/examples)
- 文档目录：[`docs/`](/Users/mozeat/workspace/smb/docs)

SMB 服务元数据核心头文件：

- [zoo_smb_service.h](/Users/mozeat/workspace/smb/include/kernal/core/zoo_smb_service.h)

---

## 4. 开发环境准备

## 4.1 必备工具

- CMake 3.16+
- C11 编译器（仓库默认 C11）
- 基础构建工具链（make 或 ninja）

## 4.2 获取代码

```bash
git clone <your-fork-or-upstream-url>
cd smb
```

---

## 5. 构建指南

## 5.1 默认构建（Release）

```bash
cmake -S . -B build
cmake --build build -j"$(nproc)"
```

## 5.2 Debug 构建

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j"$(nproc)"
```

## 5.3 启用示例程序

```bash
cmake -S . -B build -DZOO_BUILD_EXAMPLES=ON
cmake --build build -j"$(nproc)"
```

## 5.4 使用 Ninja（可选）

```bash
cmake -S . -B build -G Ninja
cmake --build build -j"$(nproc)"
```

## 5.5 启用 MQTT 3.1.1 传输

MQTT 是编译时可选后端，默认关闭且不引入第三方依赖：

```bash
cmake -S . -B build -DZOO_SMB_ENABLE_MQTT=ON
cmake --build build -j"$(nproc)"
```

在 `/etc/zoo/smb.conf` 中启用 Broker 配置：

```cfg
mqtt: {
    enabled: true;
    broker_address: "127.0.0.1";
    broker_port: 1883;
    client_id: "";
    username: "";
    password: "";
    topic_prefix: "smb";
    keepalive_seconds: 30;
    reconnect_interval_ms: 1000;
    connect_timeout_ms: 5000;
    default_qos: 1;
    clean_session: false;
};
```

Publisher 或 Subscriber 使用 `ZOO_SMB_TRANSPORT_TYPE_MQTT`。SMB topic 会映射为
`<topic_prefix>/<topic>`，入站普通 MQTT payload 对应 SMB `msg_id = 0`。
当前实现支持 MQTT 3.1.1、TCP、QoS 0/1、PUB/SUB/UNSUB、自动重连和重新订阅；
TLS、MQTT 5 属性和 QoS 2 尚未启用。

---

## 6. 测试与验证

## 6.1 运行全量测试

```bash
ctest --test-dir build --output-on-failure
```

## 6.2 运行单个测试

```bash
ctest --test-dir build -R test_zoo_smb_integration --output-on-failure
```

## 6.3 按标签运行

```bash
ctest --test-dir build -L "smb" --output-on-failure
ctest --test-dir build -L "unit" --output-on-failure
ctest --test-dir build -L "integration" --output-on-failure
```

## 6.4 扩展 SMB 集成测试

```bash
cmake -S . -B build -DZOO_ENABLE_EXTENDED_INTEGRATION_TESTS=ON
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

---

## 7. Node 角色开发（参考 examples）

SMB 的一线使用者通常是 Node 角色开发者。仓库中的 [examples/](/Users/mozeat/workspace/smb/examples) 已覆盖四类常见节点：

- Client： [client.c](/Users/mozeat/workspace/smb/examples/client_server/client.c)
- Server： [server.c](/Users/mozeat/workspace/smb/examples/client_server/server.c)
- Publisher： [publisher.c](/Users/mozeat/workspace/smb/examples/pub_sub/publisher.c)
- Subscriber： [subscriber.c](/Users/mozeat/workspace/smb/examples/pub_sub/subscriber.c)

### 7.1 Node 角色与典型 API

- Client

  - 创建：`zoo_smb_create_client(...)`
  - 请求：`zoo_smb_client_send_request(...)`
  - 收包：`zoo_smb_client_recv_reply(...)`
  - 销毁：`zoo_smb_destroy_client(...)`
- Server

  - 创建：`zoo_smb_create_server(...)`
  - 注册处理器：`zoo_smb_server_set_message_handler(...)`
  - 回复：`zoo_smb_server_send_reply(...)`
  - 销毁：`zoo_smb_destroy_server(...)`
- Publisher

  - 创建：`zoo_smb_create_publisher(...)`
  - 发布：`zoo_smb_publish_message(...)`
  - 销毁：`zoo_smb_destroy_publisher(...)`
- Subscriber

  - 创建：`zoo_smb_create_subscriber(...)`
  - 订阅：`zoo_smb_subscribe_message(...)`
  - 取消订阅：`zoo_smb_unsubscribe_message(...)`
  - 销毁：`zoo_smb_destroy_subscriber(...)`

### 7.2 最小联调路径（推荐）

先构建示例：

```bash
cmake -S . -B build -DZOO_BUILD_EXAMPLES=ON
cmake --build build -j"$(nproc)"
```

然后按角色启动：

```bash
# 终端1：Server
./stage/bin/zoo_example_server -t demo_tcp -l 2

# 终端2：Client
./stage/bin/zoo_example_client -t demo_tcp -p "hello tcp" -l 2
```

或 pub/sub：

```bash
# 终端1：Subscriber
./stage/bin/zoo_example_subscriber 2

# 终端2：Publisher
./stage/bin/zoo_example_publisher 2
```

也可以用统一脚本：

```bash
bash examples/start.sh tcp server
bash examples/start.sh tcp client
```

参考：[start.sh](/Users/mozeat/workspace/smb/examples/start.sh)、[examples/README.md](/Users/mozeat/workspace/smb/examples/README.md)

### 7.3 参数约定（client/server 示例）

命令行参数由 [parser.c](/Users/mozeat/workspace/smb/examples/common/parser.c) 统一解析，常用项：

- `-t, --target`：目标服务名
- `--topic`：消息主题
- `-p, --payload`：消息载荷
- `-l, --log-level`：日志级别（0~6）
- `--transport`：传输类型（0=UDP, 1=TCP, 2=UDP_BROADCAST, 3=UDP_MULTICAST, 4=SHM）

### 7.4 Node 开发实践建议

- 先跑通示例再改业务：优先复用示例中的初始化和销毁顺序
- 保持名称对齐：Client 的 target 应与 Server 的服务名一致
- 明确回调职责：Server 回调内做轻量处理，重任务建议异步化
- 做好退出路径：参考示例中的信号处理，确保 Ctrl+C 可优雅退出

---

## 8. 开发建议

## 8.1 命名与风格

- 代码风格遵循仓库既有 C11 规范
- 以 `snake_case` 编写函数名
- 使用 `ZOO_ERROR_TYPE` 处理错误返回

## 8.2 错误处理

- 明确检查每个 fallible 接口返回值
- 失败路径要完整清理资源
- 不要吞掉错误码，避免“看似成功”的假回退

## 8.3 分层边界

遵循 SMB 分层依赖方向，避免逆向依赖。建议参考：

- [ARCHITECTURE_DESIGN_SPECIFICATION.md](/Users/mozeat/workspace/smb/docs/architecture/ARCHITECTURE_DESIGN_SPECIFICATION.md)

---

## 9. 质量与门禁（可选但建议）

质量脚本位于 [`tools/quality/`](/Users/mozeat/workspace/smb/tools/quality)：

- 静态分析：`bash tools/quality/static_analysis.sh`
- 依赖扫描：`bash tools/quality/dependency_scan.sh`
- 基准评估：`bash tools/quality/benchmark.sh`

如需流程与证据要求，可查阅：

- [GRADE1_EXIT_CHECKLIST.md](/Users/mozeat/workspace/smb/docs/assurance/GRADE1_EXIT_CHECKLIST.md)
- [TRACEABILITY_GUIDE.md](/Users/mozeat/workspace/smb/docs/assurance/TRACEABILITY_GUIDE.md)

---

## 10. 常见问题（FAQ）

## 10.1 构建通过但测试未运行

可能原因：

- Unity 未被检测到（测试在此情况下可能自动关闭）
- 当前构建目录不是最近一次配置结果

建议：

- 重新执行 `cmake -S . -B build`
- 查看 CMake 配置输出中的测试开关信息

## 10.2 运行时服务发现不稳定

建议排查：

- 服务地址/端口是否冲突
- 传输类型是否匹配（TCP/UDP/SHM）
- 广播周期设置是否过长
- 节点网络连通性与路由策略

## 10.3 修改后出现链接错误

建议排查：

- 是否链接了正确目标（静态/共享）
- 是否在清理后重新全量构建
- 头文件与实现签名是否一致

---

## 11. 推荐阅读顺序

1. [README.md](/Users/mozeat/workspace/smb/README.md)
2. [PRODUCT_SPECIFICATION.md](/Users/mozeat/workspace/smb/docs/PRODUCT_SPECIFICATION.md)
3. [ARCHITECTURE_DESIGN_SPECIFICATION.md](/Users/mozeat/workspace/smb/docs/architecture/ARCHITECTURE_DESIGN_SPECIFICATION.md)
4. [REQUIREMENTS_CATALOG.md](/Users/mozeat/workspace/smb/docs/requirements/REQUIREMENTS_CATALOG.md)
5. [PROTOCOL_COMPATIBILITY_POLICY.md](/Users/mozeat/workspace/smb/docs/requirements/PROTOCOL_COMPATIBILITY_POLICY.md)

---

## 12. 变更记录

- 2026-10-29：初版用户开发手册创建。
- 2026-10-29：补充 Node 角色开发章节，基于 examples 给出联调路径与参数说明。
- 2026-10-29：移除用户不可见的服务元数据接口章节，聚焦 Node 使用路径。
