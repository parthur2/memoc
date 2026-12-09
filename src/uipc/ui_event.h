// ui_event.h —— 父子进程共用的事件协议（伞头，header-only，零依赖）
// 线格式（事件名 / 字段名 / 结构）在 ui_event_wire.h，解析在 ui_event_parse.h，编码在 ui_event_encode.h —— 两侧都只 include 本文件。
// 事件字段叫 sid；RPC 回包信封叫 sessionId —— 同值不同名是刻意的，别为了「统一」改成同一个名字。
#pragma once

#include "ui_event_wire.h"
#include "ui_event_parse.h"
#include "ui_event_encode.h"
