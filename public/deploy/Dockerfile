FROM golang:1.27-alpine AS build
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download
COPY . .
RUN CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o /out/tailremote-server ./cmd/tailremote-server

FROM alpine:3.21
RUN apk add --no-cache ca-certificates
COPY --from=build /out/tailremote-server /usr/local/bin/tailremote-server
VOLUME ["/data"]
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/tailremote-server", "-listen", ":8080", "-state", "/data/tailremote-server.json"]
