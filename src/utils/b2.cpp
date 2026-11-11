#include <std_include.hpp>

#include "b2.hpp"
#include "crc32.hpp"
#include "http.hpp"
#include "version.hpp"

#define V1_API_ENDPOINT "https://b2.wtf/api/gsc/v1/check-for-updates"

namespace utils::b2
{
	namespace
	{
		rapidjson::Value make_string(const std::string& value, rapidjson::Document::AllocatorType& allocator)
		{
			return {value.c_str(), static_cast<rapidjson::SizeType>(value.size()), allocator};
		}

		std::string get_string(const rapidjson::Value& object, const std::initializer_list<const char*> keys)
		{
			if (!object.IsObject())
			{
				return {};
			}

			for (const auto* key : keys)
			{
				const auto it = object.FindMember(key);
				if (it == object.MemberEnd() || it->value.IsNull())
				{
					continue;
				}

				if (it->value.IsString())
				{
					return { it->value.GetString(), it->value.GetStringLength() };
				}

				rapidjson::StringBuffer buffer;
				rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
				it->value.Accept(writer);

				return buffer.GetString();
			}

			return {};
		}

		// the status field is deliberately ignored, whether the file nodes are present tells us all we need
		std::optional<file> parse_file(const rapidjson::Value& node)
		{
			if (!node.IsObject())
			{
				return std::nullopt;
			}

			file result{
				normalize_hash(get_string(node, { "checksum", "hash", "crc32" })),
				get_string(node, { "version" }),
				get_string(node, { "download", "download_url", "url" })
			};

			if (result.download_url.empty())
			{
				return std::nullopt;
			}

			return result;
		}

		const rapidjson::Value* find_entries(const rapidjson::Value& root)
		{
			if (root.IsArray())
			{
				return &root;
			}

			if (root.IsObject())
			{
				for (const auto* key : {"data", "responses", "results"})
				{
					const auto it = root.FindMember(key);
					if (it != root.MemberEnd() && it->value.IsArray())
					{
						return &it->value;
					}
				}
			}

			return nullptr;
		}

		std::string build_request(const std::vector<std::string>& hashes)
		{
			rapidjson::Document request;
			request.SetObject();

			auto& allocator = request.GetAllocator();

			request.AddMember("version", make_string("0.9", allocator), allocator);

			rapidjson::Value check_list(rapidjson::kArrayType);
			for (const auto& hash : hashes)
			{
				check_list.PushBack(make_string(hash, allocator), allocator);
			}

			request.AddMember("check", check_list, allocator);

			rapidjson::StringBuffer buffer;
			rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
			request.Accept(writer);

			return buffer.GetString();
		}
	}

	std::string normalize_hash(std::string hash)
	{
		std::ranges::transform(hash, hash.begin(), [](const unsigned char c)
		{
			return static_cast<char>(std::toupper(c));
		});

		if (hash.starts_with("0X"))
		{
			hash.erase(0, 2);
		}

		return hash.empty() ? hash : "0x" + hash;
	}

	std::unordered_map<std::string, check_result> check(const std::vector<std::string>& hashes)
	{
		std::unordered_map<std::string, check_result> results;

		if (hashes.empty())
		{
			return results;
		}

		const auto response = http::http_post(
			V1_API_ENDPOINT,
			build_request(hashes),
			{ "Content-Type: application/json", "Accept: application/json" }
		);

	#ifdef DEBUG
		printf("b2: %s\n", response.c_str());
	#endif

		rapidjson::Document parsed;
		parsed.Parse(response.c_str());

		if (parsed.HasParseError())
		{
			throw std::runtime_error("b2 returned invalid json");
		}

		const auto* entries = find_entries(parsed);
		if (!entries)
		{
			throw std::runtime_error("b2 returned an unexpected response");
		}

		for (const auto& entry : entries->GetArray())
		{
			if (!entry.IsObject())
			{
				continue;
			}

			const auto checksum = normalize_hash(get_string(entry, { "checksum" }));
			if (checksum.empty())
			{
				continue;
			}

			check_result result;

			if (const auto it = entry.FindMember("old_file"); it != entry.MemberEnd())
			{
				result.old_file = parse_file(it->value);
			}

			if (const auto it = entry.FindMember("new_file"); it != entry.MemberEnd())
			{
				result.new_file = parse_file(it->value);
			}

			results[checksum] = std::move(result);
		}

		return results;
	}

	bool verify_file(const std::filesystem::path& path, const std::string& expected_hash)
	{
		if (!std::filesystem::exists(path))
		{
			return false;
		}

		const auto hash = crc32::from_file(path);
		if (!hash.has_value())
		{
			return false;
		}

		return normalize_hash(crc32::to_readable_string(hash.value())) == normalize_hash(expected_hash);
	}
}
