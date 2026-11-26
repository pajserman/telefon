#ifndef TELEFON_MD5_H
#define TELEFON_MD5_H

#include <string>

namespace telefon {

// Lowercase hexadecimal MD5 digest, as required by SIP Digest authentication.
std::string md5Hex(const std::string& input);

}  // namespace telefon

#endif
