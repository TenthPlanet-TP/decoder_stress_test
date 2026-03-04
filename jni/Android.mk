# Copyright 2013 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

LOCAL_PATH:= $(call my-dir)

include $(CLEAR_VARS)

# 源文件列表
LOCAL_SRC_FILES := \
    ../src/logger.cpp \
    ../src/bit_writer.cpp \
    ../src/nalu_generator_h264.cpp \
    ../src/nalu_generator_hevc.cpp \
    ../src/nalu_generator.cpp \
    ../src/annexb_parser.cpp \
    ../src/decoder_context.cpp \
    ../src/main.cpp \

# 头文件路径
LOCAL_C_INCLUDES := \
    $(LOCAL_PATH)/../include \
    $(LOCAL_PATH)/../ \

LOCAL_LDLIBS := -llog -lmediandk

LOCAL_VENDOR_MODULE := true

LOCAL_CFLAGS += -Wno-multichar -lrt
LOCAL_CFLAGS += -std=c++11

LOCAL_MODULE_TAGS := optional

LOCAL_MODULE:= decoder_stress_test

include $(BUILD_EXECUTABLE)
