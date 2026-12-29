# QI — Queiroz Intelligence (v0.3)
# Lean multi-stage container for spawning isolated "pet QI" instances on pure CPU
# Usage:
#   docker build -t qi:v0.3 .
#   docker run --rm -v "$PWD/my_vault:/vault" qi:v0.3 qi vault-status /vault
#   docker run --rm qi:v0.3 qi_test

FROM gcc:14-bookworm AS builder
WORKDIR /src
COPY Makefile ./
COPY src ./src
COPY tools ./tools
COPY tests ./tests
COPY bench ./bench
RUN make clean && make all && make test

FROM debian:bookworm-slim AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends python3 ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /qi
COPY --from=builder /src/build/qi /usr/local/bin/qi
COPY --from=builder /src/build/gguf2tdb /usr/local/bin/gguf2tdb
COPY --from=builder /src/build/qi_test /usr/local/bin/qi_test
COPY --from=builder /src/build/qi_bench /usr/local/bin/qi_bench
COPY tools/qi_agent.py /qi/qi_agent.py
RUN mkdir -p /vault
VOLUME ["/vault"]
ENTRYPOINT []
CMD ["qi", "policy"]
