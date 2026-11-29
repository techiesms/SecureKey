#include "vault_crypto.h"

#include <Preferences.h>
#include <esp_system.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

static uint8_t vaultKey[VAULT_KEY_SIZE] = {0};
static uint8_t pendingVaultKey[VAULT_KEY_SIZE] = {0};
static bool vaultUnlocked = false;
static bool rekeyPending = false;

void vaultCryptoClear(void *buffer, size_t length) {
  if (!buffer || length == 0) return;
  volatile uint8_t *bytes = static_cast<volatile uint8_t *>(buffer);
  while (length--) *bytes++ = 0;
}

static bool loadOrCreateSalt(uint8_t salt[VAULT_SALT_SIZE]) {
  Preferences prefs;
  if (!prefs.begin("skset", false)) return false;

  size_t length = prefs.getBytesLength("v_salt");
  if (length == VAULT_SALT_SIZE) {
    bool ok = prefs.getBytes("v_salt", salt, VAULT_SALT_SIZE) == VAULT_SALT_SIZE;
    prefs.end();
    return ok;
  }

  esp_fill_random(salt, VAULT_SALT_SIZE);
  size_t written = prefs.putBytes("v_salt", salt, VAULT_SALT_SIZE);
  prefs.end();
  return written == VAULT_SALT_SIZE;
}

static bool deriveKey(const char *passphrase, uint8_t output[VAULT_KEY_SIZE]) {
  if (!passphrase || !passphrase[0]) return false;

  uint8_t salt[VAULT_SALT_SIZE] = {0};
  if (!loadOrCreateSalt(salt)) return false;

  const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!md) {
    vaultCryptoClear(salt, sizeof(salt));
    return false;
  }

  mbedtls_md_context_t context;
  mbedtls_md_init(&context);
  bool ok = mbedtls_md_setup(&context, md, 1) == 0;
  if (ok) {
    ok = mbedtls_pkcs5_pbkdf2_hmac(
      &context,
      reinterpret_cast<const unsigned char *>(passphrase), strlen(passphrase),
      salt, sizeof(salt), VAULT_KDF_ITERATIONS, VAULT_KEY_SIZE, output) == 0;
  }
  mbedtls_md_free(&context);
  vaultCryptoClear(salt, sizeof(salt));

  if (!ok) {
    return false;
  }
  return true;
}

bool vaultCryptoUnlock(const char *passphrase) {
  vaultCryptoClear(vaultKey, sizeof(vaultKey));
  vaultUnlocked = deriveKey(passphrase, vaultKey);
  return vaultUnlocked;
}

bool vaultCryptoBeginRekey(const char *passphrase) {
  if (!vaultUnlocked) return false;
  vaultCryptoClear(pendingVaultKey, sizeof(pendingVaultKey));
  rekeyPending = deriveKey(passphrase, pendingVaultKey);
  return rekeyPending;
}

void vaultCryptoCommitRekey() {
  if (!rekeyPending) return;
  memcpy(vaultKey, pendingVaultKey, sizeof(vaultKey));
  vaultCryptoClear(pendingVaultKey, sizeof(pendingVaultKey));
  rekeyPending = false;
}

void vaultCryptoAbortRekey() {
  vaultCryptoClear(pendingVaultKey, sizeof(pendingVaultKey));
  rekeyPending = false;
}

void vaultCryptoLock() {
  vaultCryptoClear(vaultKey, sizeof(vaultKey));
  vaultCryptoClear(pendingVaultKey, sizeof(pendingVaultKey));
  rekeyPending = false;
  vaultUnlocked = false;
}

bool vaultCryptoIsUnlocked() {
  return vaultUnlocked;
}

static size_t buildAssociatedData(const VaultRecordEnvelope &envelope,
                                  uint8_t output[12]) {
  memcpy(output, &envelope.magic, sizeof(envelope.magic));
  output[4] = envelope.version;
  memcpy(output + 5, &envelope.id, sizeof(envelope.id));
  memcpy(output + 7, &envelope.plaintextLength, sizeof(envelope.plaintextLength));
  memset(output + 9, 0, 3);
  return 12;
}

static bool encryptWithKey(const uint8_t key[VAULT_KEY_SIZE],
                           const PassRecord &record,
                           VaultRecordEnvelope &envelope) {
  memset(&envelope, 0, sizeof(envelope));
  envelope.magic = VAULT_RECORD_MAGIC;
  envelope.version = VAULT_RECORD_VERSION;
  envelope.id = record.id;
  envelope.plaintextLength = RECORD_SIZE;
  esp_fill_random(envelope.nonce, sizeof(envelope.nonce));

  uint8_t aad[12];
  size_t aadLength = buildAssociatedData(envelope, aad);
  mbedtls_gcm_context gcm;
  mbedtls_gcm_init(&gcm);
  bool ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256) == 0;
  if (ok) {
    ok = mbedtls_gcm_crypt_and_tag(
      &gcm, MBEDTLS_GCM_ENCRYPT, RECORD_SIZE, envelope.nonce,
      sizeof(envelope.nonce), aad, aadLength,
      reinterpret_cast<const uint8_t *>(&record), envelope.ciphertext,
      VAULT_TAG_SIZE, envelope.tag) == 0;
  }
  mbedtls_gcm_free(&gcm);
  vaultCryptoClear(aad, sizeof(aad));
  return ok;
}

bool vaultCryptoEncrypt(const PassRecord &record, VaultRecordEnvelope &envelope) {
  return vaultUnlocked && encryptWithKey(vaultKey, record, envelope);
}

bool vaultCryptoEncryptPending(const PassRecord &record, VaultRecordEnvelope &envelope) {
  return rekeyPending && encryptWithKey(pendingVaultKey, record, envelope);
}

bool vaultCryptoDecrypt(const VaultRecordEnvelope &envelope, PassRecord &record) {
  if (!vaultUnlocked || envelope.magic != VAULT_RECORD_MAGIC ||
      envelope.version != VAULT_RECORD_VERSION ||
      envelope.plaintextLength != RECORD_SIZE) return false;

  uint8_t aad[12];
  size_t aadLength = buildAssociatedData(envelope, aad);
  PassRecord candidate;
  mbedtls_gcm_context gcm;
  mbedtls_gcm_init(&gcm);
  bool ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, vaultKey, 256) == 0;
  if (ok) {
    ok = mbedtls_gcm_auth_decrypt(
      &gcm, RECORD_SIZE, envelope.nonce, sizeof(envelope.nonce),
      aad, aadLength, envelope.tag, VAULT_TAG_SIZE,
      envelope.ciphertext, reinterpret_cast<uint8_t *>(&candidate)) == 0;
  }
  mbedtls_gcm_free(&gcm);
  vaultCryptoClear(aad, sizeof(aad));

  if (!ok || candidate.id != envelope.id) {
    vaultCryptoClear(&candidate, sizeof(candidate));
    return false;
  }
  record = candidate;
  vaultCryptoClear(&candidate, sizeof(candidate));
  return true;
}
