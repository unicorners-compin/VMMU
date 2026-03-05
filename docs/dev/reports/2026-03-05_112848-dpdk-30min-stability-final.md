# 纯DPDK稳定性测试报告（最终版）

- 开始时间: 2026-03-05 10:56:28
- 结束时间: 2026-03-05 11:27:17
- 时长秒: 1800
- 检查间隔秒: 30
- 执行命令: `STABILITY_DURATION_SEC=1800 STABILITY_CHECK_INTERVAL_SEC=30 POLICY_LOOPS=18200 bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
- 退出码: 0

## 结果
- PASS

## 关键日志（末尾200行）

```
[closed-loop] up env
[closed-loop] create edge bridge container
[closed-loop] build and deploy edge ros2 bridge stack to bridge container
[closed-loop] detect cloud/edge mac
[closed-loop] runtime_mac=9e:96:74:d1:1c:25 bridge_mac=3e:f0:fe:28:74:64 cloud_mac=ca:1e:d6:ed:96:02
[closed-loop] session_id=40388
[closed-loop] compile host binaries
[closed-loop] copy binaries to containers
[closed-loop] start edge runtime-dpdk-server
[closed-loop] bootstrap map from cloud (dpdk)
RESULT: OK
METRIC transport=dpdk
METRIC map_path=/home/zyren/VMMU/tmp/cloud_edge_map.csv
METRIC uav_count=4
METRIC edge_ip=10.77.0.11
METRIC edge_port=39090
[closed-loop] start edge ros2 bridge in dpdk_remote mode
[closed-loop] start cloud policy daemon (dpdk)
[closed-loop] verify edge topic
stamp:
  sec: 1772679408
  nanosec: 457802864
targets:
- uav_id: uav_0
  position:
  - 39.907739702217775
  - 116.40851081419895
  - 80.0
  priority: 1.0
  reason: vmmu_runtime_bridge
- uav_id: uav_1
  position:
  - 39.90627766289817
  - 116.40394635277816
  - 80.0
  priority: 1.0
  reason: vmmu_runtime_bridge
- uav_id: uav_2
  position:
  - 39.903120993707844
  - 116.40649211608125
  - 80.0
  priority: 1.0
  reason: vmmu_runtime_bridge
- uav_id: uav_3
  position:
  - 39.90319489774424
  - 116.4076768878916
  - 80.0
  priority: 1.0
  reason: vmmu_runtime_bridge
---
[closed-loop] stability soak start duration_sec=1800 check_interval_sec=30
[closed-loop] stability check=1 ok
[closed-loop] stability check=2 ok
[closed-loop] stability check=3 ok
[closed-loop] stability check=4 ok
[closed-loop] stability check=5 ok
[closed-loop] stability check=6 ok
[closed-loop] stability check=7 ok
[closed-loop] stability check=8 ok
[closed-loop] stability check=9 ok
[closed-loop] stability check=10 ok
[closed-loop] stability check=11 ok
[closed-loop] stability check=12 ok
[closed-loop] stability check=13 ok
[closed-loop] stability check=14 ok
[closed-loop] stability check=15 ok
[closed-loop] stability check=16 ok
[closed-loop] stability check=17 ok
[closed-loop] stability check=18 ok
[closed-loop] stability check=19 ok
[closed-loop] stability check=20 ok
[closed-loop] stability check=21 ok
[closed-loop] stability check=22 ok
[closed-loop] stability check=23 ok
[closed-loop] stability check=24 ok
[closed-loop] stability check=25 ok
[closed-loop] stability check=26 ok
[closed-loop] stability check=27 ok
[closed-loop] stability check=28 ok
[closed-loop] stability check=29 ok
[closed-loop] stability check=30 ok
[closed-loop] stability check=31 ok
[closed-loop] stability check=32 ok
[closed-loop] stability check=33 ok
[closed-loop] stability check=34 ok
[closed-loop] stability check=35 ok
[closed-loop] stability check=36 ok
[closed-loop] stability check=37 ok
[closed-loop] stability check=38 ok
[closed-loop] stability check=39 ok
[closed-loop] stability check=40 ok
[closed-loop] stability check=41 ok
[closed-loop] stability check=42 ok
[closed-loop] stability check=43 ok
[closed-loop] stability check=44 ok
[closed-loop] stability check=45 ok
[closed-loop] stability check=46 ok
[closed-loop] stability check=47 ok
[closed-loop] stability check=48 ok
[closed-loop] stability check=49 ok
[closed-loop] stability check=50 ok
[closed-loop] stability check=51 ok
[closed-loop] stability check=52 ok
[closed-loop] stability check=53 ok
[closed-loop] stability check=54 ok
[closed-loop] stability check=55 ok
[closed-loop] stability check=56 ok
[closed-loop] stability check=57 ok
[closed-loop] stability soak PASS checks=57
[closed-loop] PASS
```
