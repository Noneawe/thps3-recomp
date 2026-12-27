# The toolkit links OpenSSL::Crypto but uses nothing of it (kernel_crypto.c is portable C).
if(NOT TARGET OpenSSL::Crypto)
    add_library(OpenSSL::Crypto INTERFACE IMPORTED)
endif()
set(OpenSSL_FOUND TRUE)
