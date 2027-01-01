# API

Sunshine has a RESTful API which can be used to interact with the service.

Unless otherwise specified, authentication is required for all API calls. You can authenticate using
basic authentication with the admin username and password.

## The app on the same computer

The app needs no username and password. It uses a key that it makes on each run:

- When it starts, the host writes `app_link.json` into its settings folder:
  `{"url":"https://127.0.0.1:47990","certificate":"<PEM>"}`. The app accepts no other certificate.
- The app sends `Authorization: Bearer <key>`, where the key is 32 random bytes as 64 lowercase hexadecimal digits.
- The host accepts it when the SHA-256 of those 64 characters, also in lowercase hexadecimal, is in
  `credentials/app_key` in the settings folder, and the request comes from the same computer without a proxy.
  Otherwise the answer is 401. On Windows only administrators can write that file: `tools\remote_ultra_host.exe` does it.

The key opens every route here. The host forgets a key that has not been used for 15 minutes; the app then needs
permission again.

While a stream runs, every request with the key gets 409, except `GET`, `DELETE /api/pin`, `/api/clients/unpair` and
`/api/clients/unpair-all`. This only keeps whoever streams from using the app's screen to let more devices in. It is no
protection against somebody with full control of this computer, who has other ways.

## CSRF Protection

State-changing API endpoints (POST, DELETE) are protected against Cross-Site Request Forgery (CSRF) attacks.

**For Web Browsers:**
- Requests from same-origin (configured via `csrf_allowed_origins`) are automatically allowed
- Cross-origin requests require a CSRF token

**For Non-Browser Applications:**
- Non-browser clients (e.g. `curl`, scripts, custom apps) are **exempt** from CSRF protection
- CSRF attacks require a browser to silently attach credentials to a cross-origin request — this threat
  does not apply to non-browser clients that explicitly provide credentials with every request
- Requests with no `Origin` or `Referer` header (as is typical for non-browser clients) are automatically
  allowed without a CSRF token

**Example (browser-equivalent cross-origin request):**
```bash
# Get CSRF token
curl -u user:pass https://localhost:47990/api/csrf-token

# Use token in request
curl -u user:pass -H "X-CSRF-Token: your_token_here" \
  -X POST https://localhost:47990/api/restart
```

@htmlonly
<script src="api.js"></script>
@endhtmlonly

## GET /api/csrf-token
@copydoc confighttp::getCSRFToken()

## GET /api/apps
@copydoc confighttp::getApps()

## POST /api/apps
@copydoc confighttp::saveApp()

## POST /api/apps/close
@copydoc confighttp::closeApp()

## DELETE /api/apps/{index}
@copydoc confighttp::deleteApp()

## GET /api/audio-sinks
@copydoc confighttp::getAudioSinks()

## GET /api/browse
@copydoc confighttp::browseDirectory()

## GET /api/clients/list
@copydoc confighttp::getClients()

## POST /api/clients/unpair
@copydoc confighttp::unpair()

## POST /api/clients/unpair-all
@copydoc confighttp::unpairAll()

## POST /api/clients/update
@copydoc confighttp::updateClient()

## GET /api/connections
@copydoc confighttp::getConnections()

## GET /api/config
@copydoc confighttp::getConfig()

## GET /api/configLocale
@copydoc confighttp::getLocale()

## POST /api/config
@copydoc confighttp::saveConfig()

## GET /api/covers/{index}
@copydoc confighttp::getCover()

## POST /api/covers/upload
@copydoc confighttp::uploadCover()

## GET /api/logs
@copydoc confighttp::getLogs()

## GET /api/displays
@copydoc confighttp::getDisplays()

## POST /api/password
@copydoc confighttp::savePassword()

## GET /api/remote-ultra/password
Only for the key of the app. Returns the username of the web page, empty while there is none, and whether a stream
runs: `{"status":true,"username":"","streaming":false}`.

## POST /api/remote-ultra/password
Only for the key of the app. Sets the username and the password of the web page, without asking for the old ones:
`{"username":"admin","password":"secret"}`. Returns `{"status":true}`, 400 when one of them is empty,
or 409 while a stream runs.

## POST /api/pin
@copydoc confighttp::savePin()

## POST /api/reset-display-device-persistence
@copydoc confighttp::resetDisplayDevicePersistence()

## POST /api/reset-portal-token
@copydoc confighttp::resetPortalToken()

## POST /api/restart
@copydoc confighttp::restart()

## GET /api/virtual-input/status
@copydoc confighttp::getVirtualInputStatus()
