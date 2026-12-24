# One-shot setup container: generates the PKI and all secrets on first `docker compose up`.
# Running it in a container makes setup identical on macOS, Windows and Linux
# (macOS ships LibreSSL, whose `openssl ca` behaves differently).
FROM alpine:3.22
RUN apk add --no-cache bash openssl
COPY entrypoint.sh /entrypoint.sh
RUN chmod +x /entrypoint.sh
ENTRYPOINT ["/entrypoint.sh"]
