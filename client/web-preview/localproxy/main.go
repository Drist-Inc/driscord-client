// Browser clients use the same REST and WebSocket services as the desktop client.
package main

import (
	"crypto/sha256"
	"crypto/tls"
	"flag"
	"fmt"
	"log"
	"mime"
	"net"
	"net/http"
	"net/http/httputil"
	"net/netip"
	"net/url"
	"os"
	"path"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

const (
	defaultPage             = "driscord_web.html"
	cameraModelFile         = "portrait_pp_humansegv2_lite.dseg"
	notificationSourcesFile = "sources.json"
	proxyIdentityPath       = "/.well-known/driscord-local-proxy"
	productionAPI           = "https://api.driscord.org"
)

const (
	gatewayProtocol           = "driscord"
	gatewayCredentialProtocol = "driscord.bearer."
)

var webCredential = regexp.MustCompile(`^[A-Za-z0-9._-]+$`)
var inviteLanding = regexp.MustCompile(`^/invites/[A-Za-z0-9]{8}/?$`)
var activitySocket = regexp.MustCompile(`^/gateway/activities/[a-f0-9]{32}$`)
var channelPreviewSocket = regexp.MustCompile(`^/gateway/livekit/channel-preview/[1-9][0-9]{0,9}/PA_[A-Za-z0-9_-]{1,84}/rtc$`)

var notificationSoundFiles = []string{
	"call_ringing.wav", "call_calling.wav", "user_join.wav", "user_leave.wav",
	"stream_user_joined.wav", "stream_user_left.wav", "stream_started.wav", "stream_ended.wav",
	"mute.wav", "unmute.wav", "deafen.wav", "undeafen.wav", "message.wav",
}

var emojiSheetFiles = func() []string {
	files := make([]string, 32)
	for i := range files {
		files[i] = fmt.Sprintf("emoji-%d.svg", i)
	}
	return files
}()

var requiredRuntimeAssets = append(append([]string{
	"driscord_web.html", "driscord_web.js", "driscord_web.wasm", "driscord.svg",
	"app.js", "account.js", "extras.js", "voice.js", "admin.js", "settings.js", "english.js", "rooms.js", "space.js", "keybinds.js", "emoji.js", "conversation.js", "mentions.js", "mobile.js", "playback.js", "media-worker.js",
	"sounds.js", "invite.html", "invite.js", notificationSourcesFile,
	"app.css", "account.css", "extras.css", "conversation.css", "mentions.css", "mobile.css", "playback.css", "media-settings.css", "rooms.css", "space.css", "keybinds.css", "browser-session.js",
	"livekit-media.js", "livekit-client.umd.js", "livekit-client.LICENSE", "LICENSE-LUCIDE.txt", "LICENSE-TWEMOJI-GRAPHICS.txt",
	"driscord_rnnoise.wasm", "rnnoise-worklet.js", "audio-sensitivity-worklet.js", "rnnoise.LICENSE",
	"camera-effects-worker.mjs", "driscord_camera_effects.wasm", cameraModelFile,
	"camera-model.LICENSE", "camera-model.README.md",
}, notificationSoundFiles...), emojiSheetFiles...)

var compressedRuntimeAssets = append([]string{
	"driscord_web.html", "driscord_web.js", "driscord_web.wasm",
	"app.js", "account.js", "extras.js", "voice.js", "admin.js", "settings.js", "english.js", "rooms.js", "space.js", "keybinds.js", "emoji.js", "conversation.js", "mentions.js", "mobile.js", "playback.js", "media-worker.js",
	"sounds.js", "invite.html", "invite.js",
	"app.css", "account.css", "extras.css", "conversation.css", "mentions.css", "mobile.css", "playback.css", "media-settings.css", "rooms.css", "space.css", "keybinds.css", "browser-session.js",
	"livekit-media.js", "livekit-client.umd.js", "driscord_rnnoise.wasm", "rnnoise-worklet.js", "audio-sensitivity-worklet.js",
	"camera-effects-worker.mjs", "driscord_camera_effects.wasm", cameraModelFile,
}, emojiSheetFiles...)

var productionOnlyRuntimeAssets = []string{
	"admin.js", "settings.js", "english.js", "rooms.js", "space.js", "keybinds.js", "emoji.js", "conversation.js", "mentions.js", "mobile.js", "playback.js", "conversation.css", "mentions.css", "mobile.css", "playback.css", "media-settings.css", "rooms.css", "space.css", "keybinds.css",
}

var optionalRuntimeAssets = []string{"media-worker.js"}

func usesBrowserProtocol(path string) bool {
	return path == "/gateway" || activitySocket.MatchString(path)
}

func isBrowserRTC(path string) bool {
	switch path {
	case "/gateway/livekit/rtc", "/gateway/livekit/preview-video/rtc", "/gateway/livekit/preview-source/screen/rtc":
		return true
	default:
		return channelPreviewSocket.MatchString(path)
	}
}

func main() {
	runtime := flag.String("runtime", "", "directory with the standalone web runtime")
	apiOrigin := flag.String("api", "http://127.0.0.1:14681", "isolated local Driscord API origin")
	listen := flag.String("listen", "127.0.0.1:14688", "numeric loopback address for the browser client")
	production := flag.Bool("production", false, "serve the production web preview behind trusted HTTPS HAProxy")
	flag.Parse()

	address, err := netip.ParseAddrPort(*listen)
	if err != nil || *production && address.Port() == 0 || !*production && !address.Addr().IsLoopback() ||
		*production && !address.Addr().IsUnspecified() {
		log.Fatal("listen address must be loopback or an unspecified production address with a port")
	}
	var api *url.URL
	if *production {
		api, err = url.Parse(productionAPI)
	} else {
		api, err = localAPI(*apiOrigin)
	}
	if err != nil {
		log.Fatal("invalid API origin: ", err)
	}
	directory, err := os.OpenRoot(*runtime)
	if err != nil {
		log.Fatalf("open the WebAssembly runtime: %v", err)
	}
	defer directory.Close()
	if err := validateRuntime(directory, *production); err != nil {
		log.Fatal(err)
	}

	listener, err := net.Listen("tcp", address.String())
	if err != nil {
		log.Fatal(err)
	}
	host := listener.Addr().String()
	if !*production && host == api.Host {
		log.Fatal("the browser client and API must use distinct loopback ports")
	}
	if err := mime.AddExtensionType(".wasm", "application/wasm"); err != nil {
		log.Fatal(err)
	}
	handler := previewHandler(host, api, directory)
	if *production {
		handler = productionPreviewHandler(api, directory)
	}
	server := &http.Server{
		Handler:           handler,
		ReadHeaderTimeout: 5 * time.Second,
		IdleTimeout:       30 * time.Second,
		MaxHeaderBytes:    64 << 10,
	}
	fmt.Printf("http://%s/\n", host)
	log.Fatal(server.Serve(listener))
}

func localAPI(text string) (*url.URL, error) {
	api, err := url.Parse(text)
	if err == nil && api.Scheme == "http" && api.User == nil && api.Path == "" && !api.ForceQuery && api.RawQuery == "" && api.Fragment == "" {
		if address, err := netip.ParseAddrPort(api.Host); err == nil && address.Addr().IsLoopback() && address.Port() != 0 {
			api.Host = address.String()
			return api, nil
		}
	}
	return nil, fmt.Errorf("API must be an HTTP origin with a numeric loopback address and port")
}

func proxyIdentity(runtime, api string) string {
	return fmt.Sprintf("%x", sha256.Sum256([]byte(runtime+"\x00"+api+"\x00"+defaultPage)))
}

func previewHandler(host string, api *url.URL, directory *os.Root) http.Handler {
	return routedPreviewHandler(host, "http://"+host, api, directory, false)
}

func productionPreviewHandler(api *url.URL, directory *os.Root) http.Handler {
	return routedPreviewHandler("", "", api, directory, true)
}

func routedPreviewHandler(host, origin string, api *url.URL, directory *os.Root, production bool) http.Handler {
	transport := http.DefaultTransport.(*http.Transport).Clone()
	transport.Proxy = nil
	if production {
		transport.TLSClientConfig = &tls.Config{MinVersion: tls.VersionTLS12, ServerName: api.Hostname()}
	}
	proxy := &httputil.ReverseProxy{
		Transport: transport,
		Rewrite: func(request *httputil.ProxyRequest) {
			request.SetURL(api)
			if production {
				for _, header := range []string{"X-Real-IP", "X-Forwarded-For"} {
					request.Out.Header.Set(header, request.In.Header.Get(header))
				}
				request.Out.Header.Set("X-Forwarded-Proto", "https")
				request.Out.Header.Del("Forwarded")
				request.Out.Header.Del("X-Forwarded-Host")
				request.Out.Header.Del("X-Forwarded-Port")
				request.Out.Header.Del("X-Forwarded-Prefix")
			} else {
				request.SetXForwarded()
			}
			if activitySocket.MatchString(request.In.URL.Path) {
				// The browser Origin already matched the preview. The API checks its own Host.
				request.Out.Header.Set("Origin", api.Scheme+"://"+api.Host)
			}
		},
		ModifyResponse: func(response *http.Response) error {
			if response.StatusCode == http.StatusSwitchingProtocols && usesBrowserProtocol(response.Request.URL.Path) {
				response.Header.Set("Sec-WebSocket-Protocol", gatewayProtocol)
			}
			return nil
		},
		ErrorHandler: func(w http.ResponseWriter, _ *http.Request, _ error) {
			http.Error(w, "The local Driscord API is unavailable", http.StatusBadGateway)
		},
	}
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("Referrer-Policy", "no-referrer")
		origins := r.Header.Values("Origin")
		if production && !productionHostOrigin(r.Host, origins) ||
			!production && (r.Host != host || len(origins) > 1 || len(origins) == 1 && origins[0] != origin) {
			http.Error(w, "Open Driscord using its local URL", http.StatusForbidden)
			return
		}
		// Serve the public invitation without booting WASM or forwarding the old
		// landing URL to the API, which redirects production links back here.
		if (r.Method == http.MethodGet || r.Method == http.MethodHead) && inviteLanding.MatchString(r.URL.EscapedPath()) {
			w.Header().Set("Content-Security-Policy", "default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'; object-src 'none'")
			w.Header().Set("X-Robots-Tag", "noindex, nofollow")
			r.URL.Path = "/invite.html"
			serveAsset(w, r, directory)
			return
		}
		if path.Clean(r.URL.Path) != r.URL.Path {
			http.NotFound(w, r)
			return
		}
		if production && r.URL.Path == "/healthz" && r.Method == http.MethodGet {
			w.Header().Set("Cache-Control", "no-store")
			w.WriteHeader(http.StatusOK)
			_, _ = fmt.Fprintln(w, "ok")
			return
		}

		if !production && r.URL.Path == proxyIdentityPath {
			w.Header().Set("Cache-Control", "no-store")
			if r.Method != http.MethodGet {
				w.Header().Set("Allow", "GET")
				http.Error(w, "Method not allowed", http.StatusMethodNotAllowed)
				return
			}
			w.Header().Set("Content-Type", "text/plain; charset=utf-8")
			fmt.Fprintln(w, proxyIdentity(directory.Name(), api.String()))
			return
		}
		if rtcPath, validate := strings.CutSuffix(r.URL.Path, "/validate"); validate && isBrowserRTC(rtcPath) {
			// The SDK calls this after a failed upgrade. Driscord's RTC gateway
			// authorizes during the upgrade, so this probe must not open another room.
			w.Header().Set("Cache-Control", "no-store")
			http.Error(w, "The local Driscord media connection failed", http.StatusBadGateway)
			return
		}
		if usesBrowserProtocol(r.URL.Path) || isBrowserRTC(r.URL.Path) {
			w.Header().Set("Cache-Control", "no-store")
			if len(origins) != 1 || r.Method != http.MethodGet || !strings.EqualFold(r.Header.Get("Upgrade"), "websocket") {
				http.Error(w, "Expected a WebSocket from the local browser client", http.StatusForbidden)
				return
			}
			if !setBrowserAuthorization(r) {
				http.Error(w, "Invalid browser credential", http.StatusUnauthorized)
				return
			}
			proxy.ServeHTTP(w, r)
			return
		}
		if strings.HasPrefix(r.URL.Path, "/gateway/livekit/channel-preview/") {
			http.NotFound(w, r)
			return
		}

		prefix, _, _ := strings.Cut(strings.TrimPrefix(r.URL.Path, "/"), "/")
		switch prefix {
		case "auth", "users", "servers", "invites", "gateway", "health":
			proxy.ServeHTTP(w, r)
		default:
			serveAsset(w, r, directory)
		}
	})
}

func productionHostOrigin(host string, origins []string) bool {
	var expected string
	switch host {
	case "web.driscord.org", "web.driscord.org:443":
		expected = "https://web.driscord.org"
	case "beta.web.driscord.org", "beta.web.driscord.org:443":
		expected = "https://beta.web.driscord.org"
	default:
		return false
	}
	return len(origins) <= 1 && (len(origins) == 0 || origins[0] == expected)
}

func setBrowserAuthorization(r *http.Request) bool {
	var token string
	if usesBrowserProtocol(r.URL.Path) {
		protocols := strings.Split(strings.Join(r.Header.Values("Sec-WebSocket-Protocol"), ","), ",")
		if len(protocols) != 2 || strings.TrimSpace(protocols[0]) != gatewayProtocol || !browserProtocolQuery(r.URL) {
			return false
		}
		var found bool
		token, found = strings.CutPrefix(strings.TrimSpace(protocols[1]), gatewayCredentialProtocol)
		if !found {
			return false
		}
	} else {
		query, err := url.ParseQuery(r.URL.RawQuery)
		if err != nil || len(query["access_token"]) != 1 {
			return false
		}
		token = query.Get("access_token")
		query.Del("access_token")
		r.URL.RawQuery = query.Encode()
	}
	if len(token) > 4096 || !webCredential.MatchString(token) {
		return false
	}
	r.Header.Del("Sec-WebSocket-Protocol")
	r.Header.Set("Authorization", "Bearer "+token)
	return true
}

func browserProtocolQuery(endpoint *url.URL) bool {
	if endpoint.Path == "/gateway" {
		return endpoint.RawQuery == ""
	}
	query, err := url.ParseQuery(endpoint.RawQuery)
	if err != nil {
		return false
	}
	for key := range query {
		if key != "client_version" && key != "client_beta" {
			return false
		}
	}
	return true
}

func rootAsset(name string) bool {
	return name != "" && !strings.ContainsAny(name, `/\`) && !strings.HasPrefix(name, ".")
}

func validateRuntime(directory *os.Root, production bool) error {
	for _, name := range requiredRuntimeAssets {
		if !production && productionOnlyAsset(name) {
			continue
		}
		if optionalRuntimeAsset(name) {
			continue
		}
		info, err := directory.Stat(name)
		if err != nil || !info.Mode().IsRegular() || info.Size() == 0 {
			return fmt.Errorf("standalone web runtime is missing or has an empty asset: %s", name)
		}
	}
	for _, name := range compressedRuntimeAssets {
		if !production && productionOnlyAsset(name) {
			continue
		}
		if optionalRuntimeAsset(name) {
			continue
		}
		for _, suffix := range []string{".br", ".gz"} {
			asset := name + suffix
			info, err := directory.Stat(asset)
			if err != nil || !info.Mode().IsRegular() || info.Size() == 0 {
				return fmt.Errorf("standalone web runtime is missing or has an empty asset: %s", asset)
			}
		}
	}
	return nil
}

func optionalRuntimeAsset(name string) bool {
	return slices.Contains(optionalRuntimeAssets, name)
}

func productionOnlyAsset(name string) bool {
	for _, asset := range productionOnlyRuntimeAssets {
		if name == asset {
			return true
		}
	}
	return false
}

func serveAsset(w http.ResponseWriter, r *http.Request, directory *os.Root) {
	if r.Method != http.MethodGet && r.Method != http.MethodHead {
		w.Header().Set("Allow", "GET, HEAD")
		http.Error(w, "Method not allowed", http.StatusMethodNotAllowed)
		return
	}
	name := strings.TrimPrefix(r.URL.Path, "/")
	if name == "" {
		name = defaultPage
	}
	if !rootAsset(name) || !slices.Contains(requiredRuntimeAssets, name) {
		http.NotFound(w, r)
		return
	}
	switch path.Ext(name) {
	case ".css":
		w.Header().Set("Content-Type", "text/css; charset=utf-8")
	case ".js", ".mjs":
		w.Header().Set("Content-Type", "text/javascript; charset=utf-8")
	case ".wasm":
		w.Header().Set("Content-Type", "application/wasm")
	case ".dseg":
		if name != cameraModelFile {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "application/octet-stream")
	case ".wav":
		if !slices.Contains(notificationSoundFiles, name) {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "audio/wav")
	case ".json":
		if name != notificationSourcesFile {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "application/json")
	case ".txt":
		if name != "LICENSE-TWEMOJI-GRAPHICS.txt" {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	default:
		if contentType := mime.TypeByExtension(path.Ext(name)); contentType != "" {
			w.Header().Set("Content-Type", contentType)
		}
	}
	switch path.Ext(name) {
	case ".css", ".js", ".mjs", ".svg", ".wasm", ".dseg", ".html":
		w.Header().Add("Vary", "Accept-Encoding")
		header := strings.Join(r.Header.Values("Accept-Encoding"), ",")
		brQuality, gzipQuality := encodingQuality(header, "br"), encodingQuality(header, "gzip")
		encodings := []string{"br", "gzip"}
		if gzipQuality > brQuality {
			encodings[0], encodings[1] = encodings[1], encodings[0]
		}
		for _, encoding := range encodings {
			if encodingQuality(header, encoding) <= 0 {
				continue
			}
			if serveCompressedAsset(w, r, directory, name, encoding) {
				return
			}
		}
	case ".wav", ".json", ".txt":
	default:
		http.NotFound(w, r)
		return
	}
	file, err := directory.Open(name)
	if err != nil {
		http.NotFound(w, r)
		return
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil || !info.Mode().IsRegular() {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("Cross-Origin-Opener-Policy", "same-origin")
	w.Header().Set("Cross-Origin-Embedder-Policy", "require-corp")
	http.ServeContent(w, r, name, info.ModTime(), file)
}

func encodingQuality(header, encoding string) float64 {
	var explicit, wildcard float64
	hasExplicit, hasWildcard := false, false
	for _, value := range strings.Split(header, ",") {
		fields := strings.Split(value, ";")
		name := strings.ToLower(strings.TrimSpace(fields[0]))
		quality := 1.0
		for _, parameter := range fields[1:] {
			key, value, ok := strings.Cut(strings.TrimSpace(parameter), "=")
			if !ok || !strings.EqualFold(key, "q") {
				continue
			}
			parsed, err := strconv.ParseFloat(strings.TrimSpace(value), 64)
			if err != nil || parsed < 0 || parsed > 1 {
				quality = 0
			} else {
				quality = parsed
			}
			break
		}
		switch name {
		case encoding:
			explicit, hasExplicit = quality, true
		case "*":
			wildcard, hasWildcard = quality, true
		}
	}
	if hasExplicit {
		return explicit
	}
	if hasWildcard {
		return wildcard
	}
	return 0
}

func serveCompressedAsset(w http.ResponseWriter, r *http.Request, directory *os.Root, name, encoding string) bool {
	identity, err := directory.Open(name)
	if err != nil {
		return false
	}
	identityInfo, err := identity.Stat()
	identity.Close()
	if err != nil || !identityInfo.Mode().IsRegular() {
		return false
	}
	suffix := ".br"
	if encoding == "gzip" {
		suffix = ".gz"
	}
	file, err := directory.Open(name + suffix)
	if err != nil {
		return false
	}
	info, err := file.Stat()
	if err != nil || !info.Mode().IsRegular() || info.Size() == 0 || info.ModTime().Before(identityInfo.ModTime()) {
		file.Close()
		return false
	}
	w.Header().Set("Content-Encoding", encoding)
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("Cross-Origin-Opener-Policy", "same-origin")
	w.Header().Set("Cross-Origin-Embedder-Policy", "require-corp")
	http.ServeContent(w, r, name, info.ModTime(), file)
	file.Close()
	return true
}
