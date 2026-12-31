#include <openssl/evp.h>
#include <string.h>
#include "luks.h"
static const EVP_MD *md(int h){return h==LK_SHA1?EVP_sha1():h==LK_SHA256?EVP_sha256():EVP_sha512();}
int lk_hash(int h,const unsigned char*a,size_t n,const unsigned char*b,size_t m,unsigned char*o){static EVP_MD_CTX*x;if(!x)x=EVP_MD_CTX_new();EVP_DigestInit_ex(x,md(h),0);EVP_DigestUpdate(x,a,n);if(m)EVP_DigestUpdate(x,b,m);return !EVP_DigestFinal_ex(x,o,0);}
int lk_pbkdf2(int h,const char*p,size_t n,const unsigned char*s,size_t m,unsigned it,unsigned char*o,size_t z){return !PKCS5_PBKDF2_HMAC(p,n,s,m,it,md(h),z,o);}
int lk_aes(const unsigned char*k,size_t n,unsigned char*d,size_t z,int e){EVP_CIPHER_CTX*x=EVP_CIPHER_CTX_new();int l;EVP_CipherInit_ex(x,n==16?EVP_aes_128_ecb():EVP_aes_256_ecb(),0,k,0,e);EVP_CIPHER_CTX_set_padding(x,0);int r=!EVP_CipherUpdate(x,d,&l,d,z);EVP_CIPHER_CTX_free(x);return r;}
