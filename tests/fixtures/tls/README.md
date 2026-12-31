These self-signed certificates and the published private key are test fixtures
only. They are valid for localhost (wrong.pem uses other.invalid) from 2020
through 2039. Never use them as system trust anchors or for production TLS.
Only the diagnostic image includes ca.pem, under /usr/share/tests/.
