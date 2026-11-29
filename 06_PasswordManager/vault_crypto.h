#pragma once

#include <Arduino.h>
#include "theme.h"

constexpr uint32_t VAULT_RECORD_MAGIC = 0x534B5631UL;
constexpr uint8_t VAULT_RECORD_VERSION = 1;
constexpr size_t VAULT_SALT_SIZE = 16;
constexpr size_t VAULT_KEY_SIZE = 32;
constexpr size_t VAULT_NONCE_SIZE = 12;
constexpr size_t VAULT_TAG_SIZE = 16;
constexpr unsigned VAULT_KDF_ITERATIONS = 100000;

struct __attribute__((packed)) VaultRecordEnvelope {
  uint32_t magic;
  uint8_t version;
  uint8_t reserved[3];
  uint16_t id;
  uint16_t plaintextLength;
  uint8_t nonce[VAULT_NONCE_SIZE];
  uint8_t tag[VAULT_TAG_SIZE];
  uint8_t ciphertext[RECORD_SIZE];
};

static_assert(sizeof(VaultRecordEnvelope) == 296,
              "VaultRecordEnvelope layout must remain stable");

bool vaultCryptoUnlock(const char *passphrase);
bool vaultCryptoIsLegacyKey();
bool vaultCryptoBeginRandomMigration();
bool vaultCryptoEncryptPending(const PassRecord &record, VaultRecordEnvelope &envelope);
bool vaultCryptoCommitRandomMigration(const char *pin);
void vaultCryptoAbortRandomMigration();
bool vaultCryptoChangePin(const char *newPin);
void vaultCryptoLock();
bool vaultCryptoIsUnlocked();
bool vaultCryptoEncrypt(const PassRecord &record, VaultRecordEnvelope &envelope);
bool vaultCryptoDecrypt(const VaultRecordEnvelope &envelope, PassRecord &record);
void vaultCryptoClear(void *buffer, size_t length);
