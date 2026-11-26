// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "remote_cache.hpp"

#include <SDL3/SDL_system.h>
#include <jni.h>

namespace thumtoo {

RemoteCache::Reply
RemoteCache::get(const std::string& path_and_query) const
{
  Reply reply{};
  reply.error = "Android HTTP request failed";
  auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  if (!env || env->PushLocalFrame(8) != JNI_OK) {
    if (env) env->ExceptionClear();
    return reply;
  }

  auto fetch = [&] {
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return;
    auto cls = env->GetObjectClass(activity);
    if (!cls) return;
    auto method = env->GetStaticMethodID(cls, "fetchThumtoo",
                                         "(Ljava/lang/String;Ljava/lang/String;[I)[B");
    if (!method) return;
    auto url = env->NewStringUTF((base_ + path_and_query).c_str());
    if (!url) return;
    auto auth = env->NewStringUTF(authorization_.c_str());
    if (!auth) return;
    auto status = env->NewIntArray(1);
    if (!status) return;
    auto body = static_cast<jbyteArray>(env->CallStaticObjectMethod(cls, method, url, auth, status));
    if (env->ExceptionCheck()) return;
    jint code = 0;
    env->GetIntArrayRegion(status, 0, 1, &code);
    if (body) {
      auto length = env->GetArrayLength(body);
      reply.body.resize(static_cast<std::size_t>(length));
      if (length > 0) {
        env->GetByteArrayRegion(body, 0, length, reinterpret_cast<jbyte*>(reply.body.data()));
      }
    }
    reply.status = code;
  };
  try {
    fetch();
  } catch (...) {
    env->PopLocalFrame(nullptr);
    throw;
  }
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    reply.status = 0;
  }
  env->PopLocalFrame(nullptr);
  return reply;
}

} // namespace thumtoo
