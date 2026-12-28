# The library itself is compiled by tst_tunnel.cpp. ENet is the client's own
ENET = $$PWD/../../moonlight-common-c/moonlight-common-c/enet
INCLUDEPATH *= $$ENET/include
SOURCES *= $$ENET/callbacks.c $$ENET/compress.c $$ENET/host.c $$ENET/list.c $$ENET/packet.c $$ENET/peer.c $$ENET/protocol.c $$ENET/unix.c $$ENET/win32.c
DEFINES *= HAS_SOCKLEN_T
win32: DEFINES *= HAS_QOS_FLOWID=1 HAS_PQOS_FLOWID=1
win32: LIBS *= -lws2_32 -lwinmm
