
- 启动方式
```bash
 ./l2fwd-plugin-host -l 1 -a 0000:d8:11.0 -- -p 0x1 

# ./l2fwd -l 0-2 -n 4 --no-pci \
# --vdev 'net_virtio_user1,mac=02:02:00:00:00:01,path=/var/run/openvswitch/test-vhsot1' \
# --vdev=net_tap0,iface=tap0,mac=02:02:00:00:00:01 \
# -- -p 0x3 
```