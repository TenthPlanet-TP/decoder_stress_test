# CODEBUDDY.md

## decoder_stress_test.cpp - 压力测试程序

这个程序通过 MediaCodec 接口频繁创建、配置、启动、停止、释放解码器，模拟刷视频的场景。

核心功能：
- ✅ 频繁创建/释放解码器 (可配置迭代次数)
- ✅ 支持多线程并发测试
- ✅ 可调节切换速度 (延迟时间)
- ✅ 支持 H.264 和 HEVC 编解码器
- ✅ 支持不同分辨率 (720p/1080p/4K)
- ✅ 详细的日志输出
- ✅ 自动检测超时和失败
- ✅ 统计成功率、失败率、超时率

关键特性：
- 模拟真实的视频切换流程
- 记录每次迭代的耗时
- 检测连续失败 (可能是卡死)
- 支持中断和信号处理

## Building the Project

```bash
export PATH=~/work/tools/Android/sdk/ndk/27.0.12077973/::$PATH
cd jni
ndk-build -j20
```

## 高强度测试：1000 次迭代，2 线程，5ms 延迟
adb shell /data/local/tmp/decoder_stress_test \
    -c video/avc \
    -i 1000 \
    -t 2 \
    -d 5

## 测试说明 
这个测试通过：
- 高频切换 (可调至 5-10ms)
- 并发压力 (多线程竞争)
- 长时间运行 (1000+ 次迭代)

最大化了触发死锁的概率。