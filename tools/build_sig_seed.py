"""Pre-verified certificate signatures for BROWSER.GO1 (apps/browser/browser.c, cached_ecdsa).

On the phone an ECDSA P-384 verify takes about 12 s and a server gives up after
10-15 s. The signature of an intermediate certificate by its issuer is the same
for every site of that CA, so it is checked here, once, and only its 16-byte
key goes into the program: SHA-256("GO1 ECDSA verified", curve, hash length,
signature length, issuer point, hash of the signed part, signature), as in
sig_key() in browser.c.

Input (analysis/toolchains, not in git): ccadb-intermediates.csv, Mozilla's
intermediate certificates with PEM from
https://ccadb.my.salesforce-sites.com/mozilla/PublicAllIntermediateCertsWithPEMCSV
plus the roots in cacert.pem. Without the CSV the list is empty.

    python -m tools.build_sig_seed     # prints how many signatures were verified
"""
import base64
import csv
import datetime
import hashlib
import re

from emulator.board import ROOT

TOOLCHAINS = ROOT/'analysis/toolchains'
INTERMEDIATES = TOOLCHAINS/'ccadb-intermediates.csv'
ROOTS = TOOLCHAINS/'cacert.pem'
CURVES = {'secp256r1': 23, 'secp384r1': 24, 'secp521r1': 25}  # BearSSL curve ids
HASHES = {'sha256': 32, 'sha384': 48, 'sha512': 64}


def certificates_in(text):
    import warnings
    warnings.simplefilter("ignore")  # a few CA certificates have a non-positive serial number
    from cryptography import x509
    for block in re.findall(r'-----BEGIN CERTIFICATE-----(.+?)-----END CERTIFICATE-----', text, re.S):
        try:
            yield x509.load_der_x509_certificate(base64.b64decode(''.join(block.split())))
        except ValueError:
            continue


def key_for(issuer_point, curve, hash_name, tbs, signature):
    digest = hashlib.new(hash_name, tbs).digest()
    head = bytes([curve, len(digest), len(signature) >> 8 & 255, len(signature) & 255])
    return hashlib.sha256(b'GO1 ECDSA verified' + head + issuer_point + digest + signature).digest()[:16]


def seeds(now=None):
    """Sorted 16-byte keys of every ECDSA signature on a current Mozilla
    intermediate that verifies with the key of a certificate named as its issuer."""
    if not INTERMEDIATES.exists():
        return []
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    now = now or datetime.datetime.now(datetime.timezone.utc)
    csv.field_size_limit(1 << 30)
    with open(INTERMEDIATES, encoding='utf-8', newline='') as handle:
        rows = list(csv.DictReader(handle))
    intermediates = [c for row in rows for c in certificates_in(row.get('PEM Info', ''))]
    pool = intermediates + (list(certificates_in(ROOTS.read_text(encoding='utf-8'))) if ROOTS.exists() else [])
    by_subject = {}
    for certificate in pool:
        by_subject.setdefault(certificate.subject.public_bytes(), []).append(certificate)
    keys = set()
    for certificate in intermediates:
        if certificate.not_valid_after_utc < now:
            continue
        hash_algorithm = certificate.signature_hash_algorithm
        if hash_algorithm is None or hash_algorithm.name not in HASHES:
            continue
        if not certificate.signature_algorithm_oid.dotted_string.startswith('1.2.840.10045.4.'):
            continue  # not ECDSA
        for issuer in by_subject.get(certificate.issuer.public_bytes(), []):
            public = issuer.public_key()
            if not isinstance(public, ec.EllipticCurvePublicKey) or public.curve.name not in CURVES:
                continue
            try:
                public.verify(certificate.signature, certificate.tbs_certificate_bytes, ec.ECDSA(hash_algorithm))
            except InvalidSignature:
                continue
            point = public.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
            keys.add(key_for(point, CURVES[public.curve.name], hash_algorithm.name,
                             certificate.tbs_certificate_bytes, certificate.signature))
    return sorted(keys)


def c_source(keys):
    """browser_seed_sigs: sorted keys for a binary search in browser.c."""
    rows = [', '.join(f'0x{b:02x}' for b in key) for key in keys] or ['0']
    return ('const unsigned char browser_seed_sigs[][16] = {\n    {' + '},\n    {'.join(rows) + '}\n};\n'
            f'const unsigned browser_seed_count = {len(keys)};\n')


if __name__ == '__main__':
    found = seeds()
    print(f'{len(found)} pre-verified intermediate signatures ({len(found)*16} bytes)')
