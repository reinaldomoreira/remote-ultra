# Debian's miniupnpd uses nftables and opens IPv6 pinholes. Image and packages are of one fixed day.
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979
RUN rm /etc/apt/sources.list.d/* \
  && echo 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/20261220T000000Z trixie main' > /etc/apt/sources.list \
  && apt-get -o Acquire::Retries=5 -o APT::Update::Error-Mode=any update \
  && apt-get -o Acquire::Retries=5 install -y --no-install-recommends conntrack iproute2 miniupnpc miniupnpd-nftables nftables nodejs wireguard-tools
