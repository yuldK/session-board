#include "app/single_instance.h"

#include "core/store.h"

#include <array>
#include <string>

namespace session_board {
    namespace {
        // 같은 폴더를 다른 표기(상대 경로·`..`)로 줘도 같은 이름이 되게 한다. 기본 APFS는 대소문자를 가리지 않으므로 소문자로 맞춘다.
        std::string directory_key(const std::filesystem::path& data_directory)
        {
            std::error_code error {};
            auto text { std::filesystem::weakly_canonical(data_directory, error).u8string() };
            if (error)
                text = std::filesystem::absolute(data_directory).lexically_normal().u8string();
            for (auto& character : text)
                if (character >= u8'A' && character <= u8'Z')
                    character = static_cast<char8_t>(character - u8'A' + u8'a');
            return stable_key(std::string { text.begin(), text.end() });
        }
    } // namespace

    std::wstring_view build_flavor() noexcept
    {
#ifdef NDEBUG
        return L"release";
#else
        return L"debug";
#endif
    }

    single_instance::single_instance(const std::filesystem::path& data_directory)
    {
        try
        {
            const std::string key { directory_key(data_directory) };
            const std::wstring flavor { build_flavor() };
            const std::u8string name { u8"SessionBoard." + std::u8string { flavor.begin(), flavor.end() } + u8"." + std::u8string { key.begin(), key.end() } };
            instance_ = std::make_unique<luil::single_instance>(name);
        }
        catch (...)
        {
            instance_.reset();
        }
    }

    bool single_instance::acquire() noexcept
    {
        // 잠금을 만들지 못했으면(`status`가 실패) 막지 않고 띄운다.
        if (instance_ == nullptr || instance_->primary() || instance_->status().status != luil::platform_status::ok)
            return true;
        try
        {
            const std::array<std::u8string, 1> arguments { u8"--show" };
            const auto sent { instance_->send_to_primary(arguments, { .activate = true }) };
            // 첫째가 답하지 않으면(멈췄거나 막 끝나는 중) 이 실행이 뜬다. 첫째가 끝나며 잠금을 놓았다면 다음 실행부터 첫째가 된다.
            return sent.status != luil::platform_status::ok;
        }
        catch (...)
        {
            return true;
        }
    }

    const luil::single_instance* single_instance::instance() const noexcept
    {
        return instance_ != nullptr && instance_->primary() ? instance_.get() : nullptr;
    }
} // namespace session_board
