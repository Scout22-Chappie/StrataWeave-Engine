// No SDK link: neither the language upgrade nor private definitions may leak.
#ifdef _MSVC_LANG
static_assert(_MSVC_LANG == 201703L);
#else
static_assert(__cplusplus == 201703L);
#endif
#if defined(OMG_DX12) || defined(OMG_SHADER_RELOAD) || defined(OMG_SHADOW_SIZE) || defined(SW_NO_HUMANOID)
#error SDK definitions leaked into an unrelated parent target
#endif
#if __has_include(<engine/core/application.hpp>)
#error SDK include path leaked into an unrelated parent target
#endif
