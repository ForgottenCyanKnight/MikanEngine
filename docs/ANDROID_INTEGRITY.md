# Android 签名与启动完整性

Android APK 的签名身份在构建前指定。构建把证书 SHA-256、公钥、包名、
版本号与 ABI 编入 Java 和 SO；APK 内没有关闭校验、替换信任证书或接受
新签名的运行时配置。更换发布身份需要重新生成策略、重新编译并签包。
APK 可以被第三方重新签名，但未经修改的启动校验会拒绝陌生证书。

## 构建配置

在源码和资源目录之外创建私有配置，例如 `/private/game.signing.json`：

```json
{
  "storeFile": "/private/game-release.p12",
  "keyAlias": "game-release",
  "storePasswordEnv": "MIKAN_SIGN_STORE_PASSWORD",
  "keyPasswordEnv": "MIKAN_SIGN_KEY_PASSWORD"
}
```

支持 JKS/PKCS12 中的 RSA 或 EC 私钥。密码通过对应环境变量传入，不放进
命令参数、源码、清单或 APK。私钥、配置和环境变量由构建者管理，不能加入
项目 assets。仓库忽略常见 keystore 文件与 `*.signing.json`。

Debug 和 Release 都必须指定配置，都强制执行完整性校验；没有调试模式
免检分支。Release 的 `debuggable=false`。测试可显式选择现有调试证书，
正式分发应使用自己的发布证书。更换证书后，旧安装通常不能直接覆盖更新。

```sh
gradle -p android :app:assembleRelease \
  -PmikanProjectPath=/path/to/project \
  -PmikanSigningConfig=/private/game.signing.json \
  -PmikanVersionCode=6 -PmikanVersionName=1.0 \
  --max-workers=2 --console=plain
```

最终签名 APK 位于 `android/app/build/outputs/apk/release/app-release.apk`。
Debug 对应 `outputs/apk/debug/app-debug.apk`。AGP 的 `intermediates/apk/`
目录中的中间包没有最终完整性清单，不能作为交付包。

## 封装顺序

1. `generate<Variant>MikanIntegrity` 读取指定证书，生成 Java/native 策略。
2. 正常编译 C++、R8、资源烘焙并生成 APK 中间产物。
3. `seal<Variant>MikanApk` 针对最终 DEX、SO、Manifest、资源等 ZIP 内容
   生成 SHA-256 清单，使用相同 keystore 的私钥签署清单。
4. 添加 `assets/mikan-integrity.manifest` 和 `assets/mikan-integrity.sig`，
   执行 zipalign，再对整个 APK 签名，并核对实际签名与编译策略一致。
5. 最终原生库再通过 API 24 强符号及依赖检查。

清单不包含自身、清单签名、目录或 JAR v1 签名元数据，避免自引用。其他新增、
删除、替换的 APK 文件条目都会导致校验失败。构建中途更换签名身份也会报错。
AGP 的最终 APK artifact 经过该转换，正常 `assemble` 包含完整封装步骤。
构建机需要 JDK 17+ 和 Python 3；校验不额外引入 TLS 或第三方验证共享库。

## 启动行为

`MikanApplication.attachBaseContext()` 在正常启动流程的 Provider/SDK 初始化
前检查实际签名、包身份、清单签名、APK 全部受保护条目和安装解压后的
实际 SO。Android 7–8 走旧签名 API；Android 9+ 检查当前签名者。

C++ 进入引擎前再次通过 JNI 调用系统证书/签名 API，并使用 SO 内固定策略
独立验清单及文件 SHA-256；不依赖 Java verifier 返回的布尔值。启动通过
时 logcat 出现 `JAVA_VERIFIED` 和 `NATIVE_VERIFIED`。失败时记录
`INTEGRITY_FAILURE` 或 `NATIVE_INTEGRITY_FAILURE` 并终止本应用进程，
不创建 Vulkan 设备或进入玩法，也不删除用户存档。

每次启动读取验证一次，没有每帧扫描或可修改的磁盘免检缓存。全文件扫描
增加的启动 I/O 随包体大小增长。当前支持单个、安装时解压 SO 的 ARM64 APK；
split APK/AAB 分发及多签名者会拒绝启动，需单独适配后再使用，不能直接
把此流程套在 Play App Signing 重签后的包上。

## 验证与边界

`tests/AndroidIntegrityTests.py` 使用最终 APK、真实 APK 签名解析、生产
Java 校验器和生产 C++ JNI 校验器，分别覆盖 API 24/35 的签名接口分支。
它使用 JVM 上的 Android Context 适配器，不代表 Android 真机启动已验收。
测试包括正常包、陌生证书重签、DEX/SO/资源修改、清单修改、额外条目、
缺失清单以及安装后的 SO 替换；原生强制门禁失败必须退出进程并返回 78。
测试仅编译校验器的主机测试库，不生成 Linux 游戏运行包。

在 Linux 构建主机上，安装 GCC/G++、设置 `JAVA_HOME` 后可复测最终包：

```sh
python3 tests/AndroidIntegrityTests.py \
  --apk "$PWD/android/app/build/outputs/apk/release/app-release.apk" \
  --policy-java "$PWD/android/app/build/generated/java/generateReleaseMikanIntegrity/com/mikanengine/MikanIntegrityPolicy.java" \
  --policy-native "$PWD/android/app/build/generated/mikan-integrity/release/native/MikanIntegrityPolicy.h" \
  --signing-config /private/game.signing.json \
  --build-tools "$ANDROID_HOME/build-tools/35.0.0" \
  --output "$PWD/out/android-integrity-tests"
```

本地校验可以增加改包成本。攻击者仍可能一起修改 Java 和 SO 的校验代码，
或控制系统/注入运行进程；不能承诺所有修改都无法运行。签名校验不保证
原本经过授权签名的代码没有广告，也不保护未纳入 APK 的可写存档/下载内容。
