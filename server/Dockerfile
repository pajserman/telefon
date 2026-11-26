FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates curl bzip2 pkg-config patch python3 \
    libedit-dev libjansson-dev libsqlite3-dev libxml2-dev \
    uuid-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /build
RUN curl --fail --location https://downloads.asterisk.org/pub/telephony/asterisk/asterisk-22.12.0.tar.gz -o asterisk.tar.gz \
    && echo "f8b2ba98aac6c4ff3376bc0a2868bea6ed577ca684efb7ec739ae6e8ce6e35e2  asterisk.tar.gz" | sha256sum -c - \
    && tar -xzf asterisk.tar.gz
WORKDIR /build/asterisk-22.12.0
COPY server/asterisk-no-ssl.patch /build/asterisk-no-ssl.patch
# Asterisk 22.12.0 otherwise references a TLS symbol even in a no-SSL build.
RUN patch -p1 < /build/asterisk-no-ssl.patch \
    && ./configure --prefix=/usr --libdir=/usr/lib --with-pjproject-bundled --without-ssl --without-srtp \
    && make menuselect.makeopts \
    && menuselect/menuselect --disable BUILD_NATIVE menuselect.makeopts \
    && make -j2 \
    && make install DESTDIR=/output

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    python3 libedit2 libjansson4 libsqlite3-0 libxml2 libuuid1 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --uid 10001 --create-home telefon \
    && install -d -m 700 -o telefon -g telefon /var/lib/telefon
COPY --from=build /output/usr/ /usr/
COPY --from=build /output/var/lib/asterisk/ /var/lib/asterisk/
WORKDIR /opt/telefon
COPY server/ server/
USER telefon
VOLUME ["/var/lib/telefon"]
EXPOSE 5060/udp 10000-10199/udp
ENTRYPOINT ["python3", "-m", "server.admin", "--state", "/var/lib/telefon"]
CMD ["serve"]
