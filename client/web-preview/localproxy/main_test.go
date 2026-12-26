package main

import (
	"bytes"
	"compress/gzip"
	"fmt"
	"io"
	"mime"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"
)

const testActivitySocket = "/gateway/activities/0123456789abcdef0123456789abcdef"

func TestBrowserSignaling(t *testing.T) {
	const host = "127.0.0.1:8900"
	const origin = "http://" + host
	const token = "fake.signed.credential"
	const protocol = gatewayProtocol + ", " + gatewayCredentialProtocol + token
	upstreamRequests := make(chan *http.Request, 1)
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		upstreamRequests <- r.Clone(r.Context())
		w.WriteHeader(http.StatusNoContent)
	}))
	defer upstream.Close()
	api, err := url.Parse(upstream.URL)
	if err != nil {
		t.Fatal(err)
	}
	handler := previewHandler(host, api, nil)

	cases := []struct {
		name         string
		path         string
		origin       string
		protocol     string
		status       int
		forwardQuery string
	}{
		{"account gateway", "/gateway", origin, protocol, http.StatusNoContent, ""},
		{"activity gateway", testActivitySocket + "?client_version=0.1.37&client_beta=true", origin, protocol, http.StatusNoContent, "client_version=0.1.37&client_beta=true"},
		{"room gateway", "/gateway/livekit/rtc?access_token=" + token + "&reconnect=1", origin, "", http.StatusNoContent, "reconnect=1"},
		{"preview video gateway", "/gateway/livekit/preview-video/rtc?access_token=" + token + "&auto_subscribe=0", origin, "", http.StatusNoContent, "auto_subscribe=0"},
		{"preview video requires origin", "/gateway/livekit/preview-video/rtc?access_token=" + token, "", "", http.StatusForbidden, ""},
		{"preview video requires credential", "/gateway/livekit/preview-video/rtc", origin, "", http.StatusUnauthorized, ""},
		{"preview source gateway", "/gateway/livekit/preview-source/screen/rtc?access_token=" + token + "&auto_subscribe=0", origin, "", http.StatusNoContent, "auto_subscribe=0"},
		{"preview source requires origin", "/gateway/livekit/preview-source/screen/rtc?access_token=" + token, "", "", http.StatusForbidden, ""},
		{"preview source requires credential", "/gateway/livekit/preview-source/screen/rtc", origin, "", http.StatusUnauthorized, ""},
		{"preview source fallback probe", "/gateway/livekit/preview-source/screen/rtc/validate?access_token=" + token, origin, "", http.StatusBadGateway, ""},
		{"channel preview gateway", "/gateway/livekit/channel-preview/32/PA_a-b_1/rtc?access_token=" + token + "&auto_subscribe=0", origin, "", http.StatusNoContent, "auto_subscribe=0"},
		{"channel preview requires origin", "/gateway/livekit/channel-preview/32/PA_a-b_1/rtc?access_token=" + token, "", "", http.StatusForbidden, ""},
		{"channel preview requires credential", "/gateway/livekit/channel-preview/32/PA_a-b_1/rtc", origin, "", http.StatusUnauthorized, ""},
		{"channel preview validate", "/gateway/livekit/channel-preview/32/PA_a-b_1/rtc/validate?access_token=" + token, origin, "", http.StatusBadGateway, ""},
		{"channel preview path", "/gateway/livekit/channel-preview/32/invalid/rtc?access_token=" + token, origin, "", http.StatusNotFound, ""},
		{"foreign website", "/gateway", "https://example.test", protocol, http.StatusForbidden, ""},
		{"foreign activity origin", testActivitySocket, "http://127.0.0.1:8901", protocol, http.StatusForbidden, ""},
		{"missing origin", "/gateway", "", protocol, http.StatusForbidden, ""},
		{"missing activity origin", testActivitySocket, "", protocol, http.StatusForbidden, ""},
		{"missing activity protocol", testActivitySocket, origin, gatewayProtocol, http.StatusUnauthorized, ""},
		{"account credential in URL", "/gateway?access_token=" + token, origin, protocol, http.StatusUnauthorized, ""},
		{"activity credential in URL", testActivitySocket + "?access_token=" + token, origin, protocol, http.StatusUnauthorized, ""},
		{"RTC duplicate credential", "/gateway/livekit/rtc?access_token=" + token + "&access_token=other", origin, "", http.StatusUnauthorized, ""},
		{"RTC fallback probe", "/gateway/livekit/rtc/validate?access_token=" + token, origin, "", http.StatusBadGateway, ""},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			r := httptest.NewRequest(http.MethodGet, origin+test.path, nil)
			r.Header.Set("Connection", "Upgrade")
			r.Header.Set("Upgrade", "websocket")
			if test.origin != "" {
				r.Header.Set("Origin", test.origin)
			}
			if test.protocol != "" {
				r.Header.Set("Sec-WebSocket-Protocol", test.protocol)
			}
			w := httptest.NewRecorder()
			handler.ServeHTTP(w, r)
			if w.Code != test.status {
				t.Errorf("response: got %d, want %d", w.Code, test.status)
			}
			select {
			case forwarded := <-upstreamRequests:
				if test.status != http.StatusNoContent {
					t.Fatal("rejected request reached upstream")
				}
				if forwarded.Header.Get("Authorization") != "Bearer "+token || forwarded.Header.Get("Sec-WebSocket-Protocol") != "" {
					t.Error("upstream must see the credential only in Authorization")
				}
				if forwarded.URL.RawQuery != test.forwardQuery || forwarded.Header.Get("Upgrade") != "websocket" {
					t.Error("upstream must retain the signaling options and WebSocket upgrade")
				}
				forwardOrigin := origin
				if forwarded.URL.Path == testActivitySocket {
					forwardOrigin = upstream.URL
				}
				if forwarded.Host != api.Host || forwarded.Header.Get("Origin") != forwardOrigin {
					t.Error("only the Activity WebSocket must use the upstream origin")
				}
			default:
				if test.status == http.StatusNoContent {
					t.Error("upgrade did not reach upstream")
				}
			}
		})
	}
}

func TestPublicInvitationServesLandingAndProxiesOnlyAPIRequests(t *testing.T) {
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("X-Path", r.URL.Path)
		w.WriteHeader(http.StatusNoContent)
	}))
	defer upstream.Close()
	api, err := url.Parse(upstream.URL)
	if err != nil {
		t.Fatal(err)
	}
	directory := t.TempDir()
	if err := os.WriteFile(filepath.Join(directory, "invite.html"), []byte("landing"), 0o600); err != nil {
		t.Fatal(err)
	}
	root, err := os.OpenRoot(directory)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	handler := productionPreviewHandler(api, root)
	for _, host := range []string{"web.driscord.org", "beta.web.driscord.org"} {
		for _, path := range []string{"/invites/aB12Cd34", "/invites/aB12Cd34/"} {
			for _, method := range []string{http.MethodGet, http.MethodHead} {
				request := httptest.NewRequest(method, "https://"+host+path, nil)
				reply := httptest.NewRecorder()
				handler.ServeHTTP(reply, request)
				if reply.Code != http.StatusOK || reply.Header().Get("Content-Security-Policy") == "" ||
					method == http.MethodGet && reply.Body.String() != "landing" ||
					method == http.MethodHead && reply.Body.Len() != 0 {
					t.Fatalf("%s %s should serve only the public landing page: %d", method, path, reply.Code)
				}
			}
		}
	}
	for _, test := range []struct{ method, path string }{
		{"GET", "/invites/aB12Cd34/preview"}, {"GET", "/invites/aB12Cd34/cover/1"},
		{"GET", "/invites/client/latest"}, {"POST", "/invites/aB12Cd34/accept"},
		{"POST", "/invites/aB12Cd34"}, {"GET", "/invites/aB12Cd345"},
	} {
		request := httptest.NewRequest(test.method, "https://web.driscord.org"+test.path, nil)
		reply := httptest.NewRecorder()
		handler.ServeHTTP(reply, request)
		if reply.Code != http.StatusNoContent || reply.Header().Get("X-Path") != test.path {
			t.Fatalf("%s %s should remain on the API", test.method, test.path)
		}
	}
}

func TestProductionPreviewUsesExactOriginsAndPreservesAPIPaths(t *testing.T) {
	const token = "fake.signed.credential"
	requests := make(chan *http.Request, 3)
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests <- r.Clone(r.Context())
		w.WriteHeader(http.StatusNoContent)
	}))
	defer upstream.Close()
	api, err := url.Parse(upstream.URL)
	if err != nil {
		t.Fatal(err)
	}
	directory := t.TempDir()
	if err := os.WriteFile(filepath.Join(directory, defaultPage), []byte("client"), 0o600); err != nil {
		t.Fatal(err)
	}
	root, err := os.OpenRoot(directory)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	handler := productionPreviewHandler(api, root)

	for _, host := range []string{"web.driscord.org", "beta.web.driscord.org"} {
		request := httptest.NewRequest(http.MethodGet, "https://"+host+"/", nil)
		request.Host = host
		request.Header.Set("Origin", "https://"+host)
		reply := httptest.NewRecorder()
		handler.ServeHTTP(reply, request)
		if reply.Code != http.StatusOK || reply.Body.String() != "client" {
			t.Errorf("%s: expected its own web origin, got %d", host, reply.Code)
		}
	}
	for _, test := range []struct {
		host   string
		origin string
	}{
		{"attacker.example", "https://attacker.example"},
		{"web.driscord.org", "https://beta.web.driscord.org"},
		{"beta.web.driscord.org", "https://web.driscord.org"},
	} {
		request := httptest.NewRequest(http.MethodGet, "https://"+test.host+"/", nil)
		request.Host = test.host
		request.Header.Set("Origin", test.origin)
		reply := httptest.NewRecorder()
		handler.ServeHTTP(reply, request)
		if reply.Code != http.StatusForbidden {
			t.Errorf("%s from %s: expected rejection, got %d", test.host, test.origin, reply.Code)
		}
	}

	request := httptest.NewRequest(http.MethodGet, "https://web.driscord.org/servers/1?limit=20", nil)
	request.Host = "web.driscord.org"
	request.Header.Set("Origin", "https://web.driscord.org")
	request.Header.Set("X-Real-IP", "192.0.2.10")
	request.Header.Set("X-Forwarded-For", "192.0.2.10")
	reply := httptest.NewRecorder()
	handler.ServeHTTP(reply, request)
	forwarded := <-requests
	if reply.Code != http.StatusNoContent || forwarded.URL.Path != "/servers/1" || forwarded.URL.RawQuery != "limit=20" ||
		forwarded.Host != api.Host || forwarded.Header.Get("X-Real-IP") != "192.0.2.10" ||
		forwarded.Header.Get("X-Forwarded-For") != "192.0.2.10" || forwarded.Header.Get("X-Forwarded-Proto") != "https" {
		t.Fatal("same-origin REST paths should pass through to the fixed API with trusted edge identity")
	}

	request = httptest.NewRequest(http.MethodGet,
		"https://web.driscord.org/gateway/livekit/rtc?access_token="+token+"&reconnect=1", nil)
	request.Host = "web.driscord.org"
	request.Header.Set("Origin", "https://web.driscord.org")
	request.Header.Set("Upgrade", "websocket")
	request.Header.Set("Connection", "Upgrade")
	reply = httptest.NewRecorder()
	handler.ServeHTTP(reply, request)
	forwarded = <-requests
	if reply.Code != http.StatusNoContent || forwarded.URL.Path != "/gateway/livekit/rtc" || forwarded.URL.RawQuery != "reconnect=1" ||
		forwarded.Header.Get("Authorization") != "Bearer "+token || forwarded.Header.Get("Sec-WebSocket-Protocol") != "" {
		t.Fatal("production RTC must use the existing single-query-token to Bearer translation")
	}

	request = httptest.NewRequest(http.MethodGet, "https://web.driscord.org/gateway", nil)
	request.Host = "web.driscord.org"
	request.Header.Set("Origin", "https://web.driscord.org")
	request.Header.Set("Upgrade", "websocket")
	request.Header.Set("Connection", "Upgrade")
	request.Header.Set("Sec-WebSocket-Protocol", gatewayProtocol+", "+gatewayCredentialProtocol+token)
	reply = httptest.NewRecorder()
	handler.ServeHTTP(reply, request)
	forwarded = <-requests
	if reply.Code != http.StatusNoContent || forwarded.Header.Get("Authorization") != "Bearer "+token ||
		forwarded.Header.Get("Sec-WebSocket-Protocol") != "" {
		t.Fatal("production account gateway must use the existing subprotocol to Bearer translation")
	}
}

func TestActivityResourcesKeepTheirOwnCredentials(t *testing.T) {
	const origin = "http://127.0.0.1:8900"
	const protocol = gatewayProtocol + ", " + gatewayCredentialProtocol + "fake.signed.credential"
	requests := make(chan *http.Request, 1)
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests <- r.Clone(r.Context())
		w.WriteHeader(http.StatusNoContent)
	}))
	defer upstream.Close()
	api, err := url.Parse(upstream.URL)
	if err != nil {
		t.Fatal(err)
	}
	handler := previewHandler("127.0.0.1:8900", api, nil)
	for _, resource := range []string{
		"/gateway/activities/sdk.js",
		"/gateway/activities/apps/music/icon.svg",
		"/gateway/activities/resources/0123456789abcdef0123456789abcdef/music/status",
		"/gateway/activities/native/0123456789abcdef0123456789abcdef/resources",
	} {
		r := httptest.NewRequest(http.MethodGet, origin+resource, nil)
		r.Header.Set("Origin", origin)
		r.Header.Set("Sec-WebSocket-Protocol", protocol)
		r.Header.Set("Cookie", "activity_view=sample")
		w := httptest.NewRecorder()
		handler.ServeHTTP(w, r)
		if w.Code != http.StatusNoContent {
			t.Fatalf("%s: unexpected response %d", resource, w.Code)
		}
		forwarded := <-requests
		if forwarded.Header.Get("Authorization") != "" || forwarded.Header.Get("Origin") != origin ||
			forwarded.Header.Get("Cookie") != r.Header.Get("Cookie") {
			t.Errorf("%s: proxy rewrote the Activity resource authorization", resource)
		}
	}
}

func TestGatewayUpgradeSelectsPublicSubprotocol(t *testing.T) {
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		conn, wire, err := http.NewResponseController(w).Hijack()
		if err != nil {
			t.Error(err)
			return
		}
		defer conn.Close()
		_, err = fmt.Fprint(wire, "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n")
		if err == nil {
			err = wire.Flush()
		}
		if err != nil {
			t.Error(err)
		}
	}))
	defer upstream.Close()
	api, err := url.Parse(upstream.URL)
	if err != nil {
		t.Fatal(err)
	}
	server := httptest.NewUnstartedServer(nil)
	server.Config.Handler = previewHandler(server.Listener.Addr().String(), api, nil)
	server.Start()
	defer server.Close()

	for _, endpoint := range []string{"/gateway", testActivitySocket} {
		t.Run(endpoint, func(t *testing.T) {
			r, err := http.NewRequest(http.MethodGet, server.URL+endpoint, nil)
			if err != nil {
				t.Fatal(err)
			}
			r.Header.Set("Origin", server.URL)
			r.Header.Set("Connection", "Upgrade")
			r.Header.Set("Upgrade", "websocket")
			r.Header.Set("Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ==")
			r.Header.Set("Sec-WebSocket-Version", "13")
			r.Header.Set("Sec-WebSocket-Protocol", gatewayProtocol+", "+gatewayCredentialProtocol+"fake.signed.credential")
			response, err := server.Client().Do(r)
			if err != nil {
				t.Fatal(err)
			}
			defer response.Body.Close()
			if response.StatusCode != http.StatusSwitchingProtocols || response.Header.Get("Sec-WebSocket-Protocol") != gatewayProtocol {
				t.Error("the upgrade response must select the credential-free protocol")
			}
		})
	}
}

func TestLauncherProbeIdentifiesRuntimeAndUpstream(t *testing.T) {
	const host = "127.0.0.1:14688"
	directory := t.TempDir()
	root, err := os.OpenRoot(directory)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	api, err := localAPI("http://127.0.0.1:14681")
	if err != nil {
		t.Fatal(err)
	}
	identity := proxyIdentity(directory, api.String())
	for _, other := range []string{
		proxyIdentity(filepath.Join(directory, "other"), api.String()),
		proxyIdentity(directory, "http://127.0.0.1:14682"),
	} {
		if identity == other {
			t.Fatal("the probe must distinguish different proxy configurations")
		}
	}
	for _, test := range []struct {
		method string
		origin string
		status int
	}{
		{http.MethodGet, "", http.StatusOK},
		{http.MethodGet, "http://127.0.0.1:14689", http.StatusForbidden},
		{http.MethodPost, "", http.StatusMethodNotAllowed},
	} {
		r := httptest.NewRequest(test.method, "http://"+host+proxyIdentityPath, nil)
		if test.origin != "" {
			r.Header.Set("Origin", test.origin)
		}
		w := httptest.NewRecorder()
		previewHandler(host, api, root).ServeHTTP(w, r)
		if w.Code != test.status {
			t.Fatalf("%s from %q: got %d, want %d", test.method, test.origin, w.Code, test.status)
		}
		if w.Code == http.StatusOK && (w.Body.String() != identity+"\n" || w.Header().Get("Cache-Control") != "no-store") {
			t.Error("the launcher probe must return the configuration fingerprint without caching")
		}
	}
}

func TestRuntimeServesStandalonePageAndCrossOriginIsolation(t *testing.T) {
	const host = "127.0.0.1:8900"
	const contents = "<!doctype html><title>Driscord client</title>"
	directory := t.TempDir()
	writeStandaloneRuntime(t, directory)
	if err := os.WriteFile(filepath.Join(directory, defaultPage), []byte(contents), 0o600); err != nil {
		t.Fatal(err)
	}
	root, err := os.OpenRoot(directory)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	for _, asset := range []string{"media-worker.js", "media-worker.js.br", "media-worker.js.gz"} {
		if err := os.Remove(filepath.Join(directory, asset)); err != nil {
			t.Fatal(err)
		}
	}
	if err := validateRuntime(root, true); err != nil {
		t.Fatalf("production startup should allow a legacy runtime without the optional media worker: %v", err)
	}
	if err := os.Remove(filepath.Join(directory, "rooms.js")); err != nil {
		t.Fatal(err)
	}
	if err := validateRuntime(root, false); err != nil {
		t.Fatalf("local startup should allow a not-yet-built lazy module: %v", err)
	}
	if err := validateRuntime(root, true); err == nil {
		t.Fatal("production runtime validation must require lazy modules")
	}
	if err := os.WriteFile(filepath.Join(directory, "rooms.js"), []byte("runtime asset"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(filepath.Join(directory, "camera-effects-worker.mjs")); err != nil {
		t.Fatal(err)
	}
	if err := validateRuntime(root, true); err == nil {
		t.Fatal("runtime validation must require camera assets")
	}
	if err := os.WriteFile(filepath.Join(directory, "camera-effects-worker.mjs"), []byte("export {};"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(directory, "media-worker.js"), []byte("self.onmessage = () => {};"), 0o600); err != nil {
		t.Fatal(err)
	}
	for _, suffix := range []string{".br", ".gz"} {
		if err := os.WriteFile(filepath.Join(directory, "media-worker.js"+suffix), []byte("compressed"), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	api, err := localAPI("http://127.0.0.1:9006")
	if err != nil {
		t.Fatal(err)
	}

	reply := httptest.NewRecorder()
	request := httptest.NewRequest(http.MethodGet, "http://"+host+"/", nil)
	previewHandler(host, api, root).ServeHTTP(reply, request)
	if reply.Code != http.StatusOK || reply.Body.String() != contents {
		t.Fatal("root must serve the standalone HTML client")
	}
	if reply.Header().Get("Cross-Origin-Opener-Policy") != "same-origin" ||
		reply.Header().Get("Cross-Origin-Embedder-Policy") != "require-corp" {
		t.Fatal("the camera runtime requires cross-origin isolation headers")
	}
	for asset, types := range map[string][]string{
		"/driscord_web.wasm":            {"application/wasm"},
		"/app.js":                       {"text/javascript", "application/javascript"},
		"/media-worker.js":              {"text/javascript"},
		"/camera-effects-worker.mjs":    {"text/javascript"},
		"/driscord.svg":                 {"image/svg+xml"},
		"/emoji-0.svg":                  {"image/svg+xml"},
		"/LICENSE-TWEMOJI-GRAPHICS.txt": {"text/plain"},
		"/message.wav":                  {"audio/wav"},
		"/sources.json":                 {"application/json"},
		"/" + cameraModelFile:           {"application/octet-stream"},
	} {
		reply := httptest.NewRecorder()
		request := httptest.NewRequest(http.MethodGet, "http://"+host+asset, nil)
		previewHandler(host, api, root).ServeHTTP(reply, request)
		contentType, _, err := mime.ParseMediaType(reply.Header().Get("Content-Type"))
		if reply.Code != http.StatusOK || err != nil || !slices.Contains(types, contentType) {
			t.Errorf("%s: unexpected response %d %q", asset, reply.Code, reply.Header().Get("Content-Type"))
		}
	}
	for asset, contentType := range map[string]string{
		"/media-worker.js":           "text/javascript; charset=utf-8",
		"/camera-effects-worker.mjs": "text/javascript; charset=utf-8",
		"/driscord_web.wasm":         "application/wasm",
	} {
		reply := httptest.NewRecorder()
		request := httptest.NewRequest(http.MethodGet, "http://"+host+asset, nil)
		previewHandler(host, api, root).ServeHTTP(reply, request)
		if reply.Header().Get("Content-Type") != contentType {
			t.Errorf("%s: got Content-Type %q, want %q", asset, reply.Header().Get("Content-Type"), contentType)
		}
		if reply.Header().Get("Cache-Control") != "no-cache" {
			t.Errorf("%s: got Cache-Control %q, want no-cache", asset, reply.Header().Get("Cache-Control"))
		}
	}
	for _, asset := range []string{"/other.dseg", "/other.onnx", "/subdir/" + cameraModelFile, "/other.wav", "/other.json",
		"/other.svg", "/emoji-32.svg", "/LICENSE-OTHER.txt", "/emoji-0.svg.br"} {
		reply := httptest.NewRecorder()
		request := httptest.NewRequest(http.MethodGet, "http://"+host+asset, nil)
		previewHandler(host, api, root).ServeHTTP(reply, request)
		if reply.Code != http.StatusNotFound {
			t.Errorf("%s: unexpected response %d", asset, reply.Code)
		}
	}
	if slices.Contains(compressedRuntimeAssets, "message.wav") || slices.Contains(compressedRuntimeAssets, notificationSourcesFile) {
		t.Fatal("notification WAVs and attribution metadata must not require compressed sidecars")
	}
	if len(emojiSheetFiles) != 32 || !slices.Contains(requiredRuntimeAssets, "LICENSE-TWEMOJI-GRAPHICS.txt") {
		t.Fatal("runtime must include all 32 emoji sheets and their license")
	}
}

func writeStandaloneRuntime(t *testing.T, directory string) {
	t.Helper()
	for _, asset := range requiredRuntimeAssets {
		contents := []byte("runtime asset")
		if asset == "driscord_web.wasm" || strings.HasSuffix(asset, ".wasm") {
			contents = []byte("\x00asm")
		}
		if err := os.WriteFile(filepath.Join(directory, asset), contents, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	for _, asset := range compressedRuntimeAssets {
		for _, suffix := range []string{".br", ".gz"} {
			if err := os.WriteFile(filepath.Join(directory, asset+suffix), []byte("compressed"), 0o600); err != nil {
				t.Fatal(err)
			}
		}
	}
}

func TestCompressedMediaRevalidation(t *testing.T) {
	directory := t.TempDir()
	root, err := os.OpenRoot(directory)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	for name, contentType := range map[string]string{
		"app.css":                      "text/css; charset=utf-8",
		"livekit-client.umd.js":        "text/javascript; charset=utf-8",
		"camera-effects-worker.mjs":    "text/javascript; charset=utf-8",
		"driscord_camera_effects.wasm": "application/wasm",
		"driscord_rnnoise.wasm":        "application/wasm",
		cameraModelFile:                "application/octet-stream",
		"emoji-0.svg":                  "image/svg+xml",
	} {
		t.Run(name, func(t *testing.T) {
			for _, suffix := range []string{"", ".br"} {
				if err := os.WriteFile(filepath.Join(directory, name+suffix), []byte(name+suffix), 0o600); err != nil {
					t.Fatal(err)
				}
			}
			request := httptest.NewRequest(http.MethodGet, "/"+name, nil)
			request.Header.Set("Accept-Encoding", "gzip, br")
			reply := httptest.NewRecorder()
			serveAsset(reply, request, root)
			if reply.Code != http.StatusOK || reply.Body.String() != name+".br" ||
				reply.Header().Get("Content-Encoding") != "br" || reply.Header().Get("Content-Type") != contentType ||
				reply.Header().Get("Vary") != "Accept-Encoding" {
				t.Fatalf("compressed response: %d %v", reply.Code, reply.Header())
			}

			request.Header.Set("If-Modified-Since", reply.Header().Get("Last-Modified"))
			reply = httptest.NewRecorder()
			serveAsset(reply, request, root)
			if reply.Code != http.StatusNotModified || reply.Body.Len() != 0 {
				t.Fatalf("unchanged resource: %d, %d bytes", reply.Code, reply.Body.Len())
			}
		})
	}
}

func TestRuntimeServesFreshCompressedAssets(t *testing.T) {
	const host = "127.0.0.1:8900"
	const js = "new client bundle"
	directory := t.TempDir()
	if err := os.WriteFile(filepath.Join(directory, "driscord_web.js"), []byte(js), 0o600); err != nil {
		t.Fatal(err)
	}
	br := []byte("brotli client bundle")
	if err := os.WriteFile(filepath.Join(directory, "driscord_web.js.br"), br, 0o600); err != nil {
		t.Fatal(err)
	}
	var gzipBytes bytes.Buffer
	writer := gzip.NewWriter(&gzipBytes)
	if _, err := writer.Write([]byte(js)); err != nil {
		t.Fatal(err)
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(directory, "driscord_web.js.gz"), gzipBytes.Bytes(), 0o600); err != nil {
		t.Fatal(err)
	}
	fresh := time.Now().Add(time.Hour)
	for _, asset := range []string{"driscord_web.js.br", "driscord_web.js.gz"} {
		if err := os.Chtimes(filepath.Join(directory, asset), fresh, fresh); err != nil {
			t.Fatal(err)
		}
	}
	root, err := os.OpenRoot(directory)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	api, err := localAPI("http://127.0.0.1:9006")
	if err != nil {
		t.Fatal(err)
	}
	handler := previewHandler(host, api, root)

	serve := func(accept string) *httptest.ResponseRecorder {
		reply := httptest.NewRecorder()
		request := httptest.NewRequest(http.MethodGet, "http://"+host+"/driscord_web.js", nil)
		request.Header.Set("Accept-Encoding", accept)
		handler.ServeHTTP(reply, request)
		return reply
	}

	if reply := serve("gzip, br"); reply.Code != http.StatusOK || reply.Header().Get("Content-Encoding") != "br" ||
		reply.Header().Get("Vary") != "Accept-Encoding" || reply.Header().Get("Content-Type") != "text/javascript; charset=utf-8" ||
		!bytes.Equal(reply.Body.Bytes(), br) {
		t.Fatal("equal-quality encodings should prefer the fresh Brotli representation")
	}
	if reply := serve("gzip;q=0.8, br;q=0.4"); reply.Code != http.StatusOK || reply.Header().Get("Content-Encoding") != "gzip" {
		t.Fatal("the higher-quality gzip representation should be selected")
	} else {
		reader, err := gzip.NewReader(reply.Body)
		if err != nil {
			t.Fatal(err)
		}
		contents, err := io.ReadAll(reader)
		reader.Close()
		if err != nil || string(contents) != js {
			t.Fatal("the gzip representation should decompress to the original bundle")
		}
	}
	if reply := serve("gzip;q=0, br;q=0"); reply.Code != http.StatusOK || reply.Header().Get("Content-Encoding") != "" || reply.Body.String() != js {
		t.Fatal("identity should be served when compressed encodings are disabled")
	}

	identity := filepath.Join(directory, "driscord_web.js")
	stale := time.Now().Add(-time.Hour)
	if err := os.Chtimes(filepath.Join(directory, "driscord_web.js.br"), stale, stale); err != nil {
		t.Fatal(err)
	}
	if reply := serve("br, gzip"); reply.Code != http.StatusOK || reply.Header().Get("Content-Encoding") != "gzip" {
		t.Fatal("a stale preferred Brotli sidecar should fall back to fresh gzip")
	}
	if err := os.Chtimes(identity, time.Now().Add(time.Hour), time.Now().Add(time.Hour)); err != nil {
		t.Fatal(err)
	}
	if reply := serve("br, gzip"); reply.Code != http.StatusOK || reply.Header().Get("Content-Encoding") != "" || reply.Body.String() != js {
		t.Fatal("stale compressed sidecars should fall back to the identity asset")
	}
}

func TestProductionHostAndOriginAreIsolated(t *testing.T) {
	for _, host := range []string{"web.driscord.org", "beta.web.driscord.org"} {
		if !productionHostOrigin(host, nil) || !productionHostOrigin(host+":443", []string{"https://" + host}) {
			t.Fatalf("expected %s to be allowed", host)
		}
		if productionHostOrigin(host, []string{"https://other.invalid"}) ||
			productionHostOrigin(host, []string{"https://" + host, "https://" + host}) {
			t.Fatalf("accepted foreign or duplicate Origin for %s", host)
		}
	}
	if productionHostOrigin("other.web.driscord.org", nil) {
		t.Fatal("accepted unknown production host")
	}
}
