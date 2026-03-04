# CODEBUDDY.md

This file provides guidance to CodeBuddy Code when working with code in this repository.

## 项目概述

Android MediaCodec 解码器压力测试工具，用于复现 OMX IL 解码器卡死问题。通过高频创建/释放解码器模拟刷视频场景。

## 构建命令

```bash
# 设置 NDK 路径
export PATH=~/work/tools/Android/sdk/ndk/27.0.12077973:$PATH

# 构建
cd jni && ndk-build -j20

# 推送到设备
adb push ../libs/arm64-v8a/decoder_stress_test /data/local/tmp/
```

## 运行测试

```bash
# 基本测试 (H.264, 100 次迭代)
adb shell /data/local/tmp/decoder_stress_test -c video/avc -i 100

# 高强度测试 (1000 次, 2 线程, 5ms 延迟)
adb shell /data/local/tmp/decoder_stress_test \
    -c video/avc \
    -i 1000 \
    -t 2 \
    -d 5

# HEVC 测试
adb shell /data/local/tmp/decoder_stress_test \
    -c video/hevc \
    -w 1920 -h 1080 \
    -i 500

# 查看日志
adb logcat -s DecoderStressTest
```

## 命令行参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `-c` | 编解码器 MIME 类型 | video/avc |
| `-w` | 视频宽度 | 1920 |
| `-h` | 视频高度 | 1080 |
| `-i` | 测试迭代次数 | 100 |
| `-t` | 并发线程数 | 1 |
| `-d` | 周期间隔延迟 (ms) | 10 |
| `-v` | 日志详细程度 (0-2) | 1 |

## 架构

```
decoder_stress_test.cpp          # 主程序
jni/
├── Android.mk                   # NDK 构建配置
└── Application.mk               # NDK 应用配置
```

### 核心组件

**BitWriter 类** (`decoder_stress_test.cpp:76-146`)
- 位级数据写入器
- 支持 Exp-Golomb 编码 (ue/se)
- 用于生成 H.264/H.265 NAL 单元

**帧生成函数**
- H.264: `generate_sps_h264`, `generate_pps_h264`, `generate_idr_slice_h264`
- H.265: `generate_vps_hevc`, `generate_sps_hevc`, `generate_pps_hevc`, `generate_idr_slice_hevc`

**双线程解码模式** (`decoder_stress_test.cpp:833-981`)
- `input_thread_func`: 输入线程，提交帧数据到解码器
- `output_thread_func`: 输出线程，从解码器获取解码结果

**测试流程** (`test_decoder_cycle`, `decoder_stress_test.cpp:986-1158`)
1. 创建解码器 (`AMediaCodec_createDecoderByType`)
2. 配置解码器 (`AMediaCodec_configure`)
3. 启动解码器 (`AMediaCodec_start`)
4. 发送配置数据 (SPS/PPS/VPS)
5. 双线程解码
6. 停止解码器 (`AMediaCodec_stop`)
7. 释放解码器 (`AMediaCodec_delete`)

### NALU 类型定义

```cpp
// H.264
NALU_TYPE_SLICE (0x01), NALU_TYPE_IDR (0x05), NALU_TYPE_SPS (0x07), NALU_TYPE_PPS (0x08)

// H.265
HEVC_NALU_TYPE_VPS (32), HEVC_NALU_TYPE_SPS (33), HEVC_NALU_TYPE_PPS (34), HEVC_NALU_TYPE_IDR (19)
```

## 依赖

- Android NDK r27+
- Android API 28+ (Android 9.0)
- libmediandk, liblog
