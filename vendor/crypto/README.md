# Reticulum's Ed25519 and X25519 dependencies

These are the existing reference implementations used by Reticulum in
SolarOS, copied from SolarOS commit `8f0de56e`.

- `ed25519/` contains the key generation, signing, and verification files
  from `src/vendor/meshcore/ed25519`. See [license.txt](ed25519/license.txt).
- `x25519/` comes from `components/wireguard_lwip/src/crypto/refc`. See
  [x25519-license.txt](x25519/x25519-license.txt).
