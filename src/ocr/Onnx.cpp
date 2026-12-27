#include <lexiglance/ocr/Onnx.h>

#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>

#include <onnxruntime_c_api.h>

#include <array>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
	#include <windows.h>
#else
	#include <dlfcn.h>
#endif

namespace lexiglance::ocr
{

	namespace
	{

		// The oldest runtime whose C API has everything used here; newer ones answer for it too.
		constexpr std::uint32_t api_version = 16;

#ifdef _WIN32
		constexpr std::array library_names{ "onnxruntime.dll" };
	#if defined( _M_ARM64 ) || defined( __aarch64__ )
		constexpr std::string_view vc_redist_url = "https://aka.ms/vs/17/release/vc_redist.arm64.exe";
	#else
		constexpr std::string_view vc_redist_url = "https://aka.ms/vs/17/release/vc_redist.x64.exe";
	#endif
#elifdef __APPLE__
		// A bare name is looked for in /usr/local/lib only: Homebrew on Apple silicon and MacPorts are named in full.
		constexpr std::array library_names{ "libonnxruntime.dylib", "/opt/homebrew/lib/libonnxruntime.dylib", "/opt/local/lib/libonnxruntime.dylib" };
#else
		constexpr std::array library_names{ "libonnxruntime.so", "libonnxruntime.so.1" };
#endif

		// Why the library at `candidate` did not load, in words the user can act on.
		text::Both loadError( [[maybe_unused]] const std::filesystem::path& candidate )
		{
#ifdef _WIN32
			const DWORD       code    = GetLastError();
			const std::string missing = missingVcRuntime();
			if ( !missing.empty() )
			{
				// What to do about it on a line of its own: the settings application installs it at a click, and the
				// address is for anyone reading this outside it. Short first line, so it reads at a glance.
				return text::both(
						"ONNX Runtime needs {}, which this computer does not have ({} cannot be found).\n"
						"Lexiglance can install it: Overview, Check health, Download and install. By hand: {}",
						text::known( vc_runtime_absent ),
						missing,
						vc_redist_url
				);
			}
			return text::both( "cannot load {} (Windows error {})", candidate.filename().string(), code );
#else
			const char* reason = dlerror();
			return reason != nullptr ? text::Both( reason ) : text::known( runtime_absent );
#endif
		}

		struct Entry
		{
			void*      symbol = nullptr;
			text::Both error;
		};

		// ONNX Runtime's entry point, from our own copy of the library or else the system's. Not on Windows: the
		// onnxruntime.dll in System32 is Windows' own, an older release that cannot read the models.
		Entry entryPoint( const std::filesystem::path& directory )
		{
#ifdef _WIN32
			const std::vector<std::filesystem::path> candidates{ directory / library_names.front() };
#else
			std::vector<std::filesystem::path> candidates{ directory / library_names.front() };
			candidates.insert( candidates.end(), library_names.begin(), library_names.end() );
#endif
			Entry entry;
			for ( const auto& candidate : candidates )
			{
#ifdef _WIN32
				if ( HMODULE library = LoadLibraryExW( candidate.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH ); library != nullptr )
				{
					entry.symbol = reinterpret_cast<void*>( GetProcAddress( library, "OrtGetApiBase" ) );
					return entry;
				}
#else
				if ( void* library = dlopen( candidate.c_str(), RTLD_NOW | RTLD_LOCAL ); library != nullptr )
				{
					entry.symbol = dlsym( library, "OrtGetApiBase" );
					return entry;
				}
#endif
				// The first candidate is our own copy, whose absence is the ordinary "not downloaded yet" case.
				std::error_code ec;
				if ( std::filesystem::exists( candidate, ec ) )
				{
					entry.error = loadError( candidate );
				}
			}
			if ( entry.error.empty() )
			{
				std::error_code ec;
				const bool      waiting = process::guarded() && std::filesystem::exists( paths::ocrDir() / "runtime" / library_names.front(), ec );
				entry.error             = waiting ? text::both( "{}, so it isn't loaded. Click Run as administrator to add it: Windows asks once more", text::known( runtime_not_approved ) ) : text::known( runtime_absent );
			}
			return entry;
		}

		struct Runtime
		{
			const OrtApi* api = nullptr;
			OrtEnv*       env = nullptr;
			text::Both    error;
		};

		// One runtime and environment for the whole process; the library stays loaded until exit. Until one has loaded
		// every call tries again, since the runtime can be downloaded while the daemon runs.
		Runtime runtime( const std::filesystem::path& directory )
		{
			static Runtime         instance;
			static std::mutex      mutex;
			const std::scoped_lock lock( mutex );
			if ( instance.api != nullptr )
			{
				return instance;
			}
			Entry entry = entryPoint( directory );
			if ( entry.symbol == nullptr )
			{
				instance.error = std::move( entry.error );
				return instance;
			}
			using GetApiBase  = const OrtApiBase* ( * )();
			const auto    get = reinterpret_cast<GetApiBase>( entry.symbol );
			const OrtApi* api = get != nullptr ? get()->GetApi( api_version ) : nullptr;
			if ( api == nullptr )
			{
				instance.error = text::both( "ONNX Runtime is too old (1.16 or newer is needed)" );
				return instance;
			}
			if ( OrtStatus* status = api->CreateEnv( ORT_LOGGING_LEVEL_ERROR, "lexiglance", &instance.env ); status != nullptr )
			{
				instance.error = api->GetErrorMessage( status );
				api->ReleaseStatus( status );
				return instance;
			}
			instance.api = api;
			return instance;
		}

		// For calls whose failure changes nothing (tuning options, freeing names): the status is released all the same.
		void ignore( const OrtApi* api, OrtStatus* status )
		{
			if ( status != nullptr )
			{
				api->ReleaseStatus( status );
			}
		}

		Result<> check( const OrtApi* api, OrtStatus* status )
		{
			if ( status == nullptr )
			{
				return {};
			}
			const std::string message = api->GetErrorMessage( status );
			api->ReleaseStatus( status );
			return fail( "{}", message );
		}

		// A copy of an output. A model may give any type, and one of smaller elements would be read past its end.
		Result<Tensor> floats( const OrtApi* api, OrtValue* output )
		{
			OrtTensorTypeAndShapeInfo* info = nullptr;
			if ( auto described = check( api, api->GetTensorTypeAndShape( output, &info ) ); !described )
			{
				return std::unexpected( described.error() );
			}
			Tensor                    tensor;
			ONNXTensorElementDataType type  = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
			std::size_t               count = 0;
			std::size_t               dims  = 0;
			void*                     data  = nullptr;
			ignore( api, api->GetTensorElementType( info, &type ) );
			ignore( api, api->GetDimensionsCount( info, &dims ) );
			tensor.shape.resize( dims );
			ignore( api, api->GetDimensions( info, tensor.shape.data(), dims ) );
			ignore( api, api->GetTensorShapeElementCount( info, &count ) );
			api->ReleaseTensorTypeAndShapeInfo( info );
			if ( type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT )
			{
				return fail( "the model's output is not of 32-bit floats (type {})", static_cast<int>( type ) );
			}
			if ( count > 0 && check( api, api->GetTensorMutableData( output, &data ) ) && data != nullptr )
			{
				const auto* values = static_cast<const float*>( data );
				tensor.data.assign( values, values + count );
			}
			return tensor;
		}

	} // namespace

	Result<std::unique_ptr<OnnxModel>> OnnxModel::load( const std::filesystem::path& model, const std::filesystem::path& runtime_dir, int threads )
	{
		const Runtime rt = runtime( runtime_dir );
		if ( rt.api == nullptr )
		{
			return fail( "{}", rt.error );
		}
		const OrtApi* api = rt.api;

		std::unique_ptr<OnnxModel> result( new OnnxModel() );
		result->api_ = api;

		OrtSessionOptions* options = nullptr;
		if ( auto made = check( api, api->CreateSessionOptions( &options ) ); !made )
		{
			return std::unexpected( made.error() );
		}
		ignore( api, api->SetIntraOpNumThreads( options, threads ) );
		ignore( api, api->SetInterOpNumThreads( options, 1 ) );
		ignore( api, api->SetSessionGraphOptimizationLevel( options, ORT_ENABLE_ALL ) );
		// Idle worker threads sleep instead of spinning: far less CPU while the pointer moves, for a little latency.
		ignore( api, api->AddSessionConfigEntry( options, "session.intra_op.allow_spinning", "0" ) );
		ignore( api, api->AddSessionConfigEntry( options, "session.inter_op.allow_spinning", "0" ) );
		const auto created = check( api, api->CreateSession( rt.env, model.c_str(), options, &result->session_ ) );
		api->ReleaseSessionOptions( options );
		if ( !created )
		{
			return fail( "cannot load {}: {}", model.filename().string(), created.error().message );
		}
		if ( auto memory = check( api, api->CreateCpuMemoryInfo( OrtArenaAllocator, OrtMemTypeDefault, &result->memory_ ) ); !memory )
		{
			return std::unexpected( memory.error() );
		}

		OrtAllocator* allocator = nullptr;
		ignore( api, api->GetAllocatorWithDefaultOptions( &allocator ) );
		char* name = nullptr;
		if ( check( api, api->SessionGetInputName( result->session_, 0, allocator, &name ) ) && name != nullptr )
		{
			result->input_ = name;
			ignore( api, api->AllocatorFree( allocator, name ) );
		}
		name = nullptr;
		if ( check( api, api->SessionGetOutputName( result->session_, 0, allocator, &name ) ) && name != nullptr )
		{
			result->output_ = name;
			ignore( api, api->AllocatorFree( allocator, name ) );
		}
		if ( result->input_.empty() || result->output_.empty() )
		{
			return fail( "{} has no usable input or output", model.filename().string() );
		}
		return result;
	}

	OnnxModel::~OnnxModel()
	{
		if ( api_ != nullptr )
		{
			if ( session_ != nullptr )
			{
				api_->ReleaseSession( session_ );
			}
			if ( memory_ != nullptr )
			{
				api_->ReleaseMemoryInfo( memory_ );
			}
		}
	}

	Result<Tensor> OnnxModel::run( std::span<float> input, std::span<const std::int64_t> shape )
	{
		OrtValue* value = nullptr;
		if ( auto made = check( api_, api_->CreateTensorWithDataAsOrtValue( memory_, input.data(), input.size_bytes(), shape.data(), shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &value ) ); !made )
		{
			return std::unexpected( made.error() );
		}
		const char* input_name  = input_.c_str();
		const char* output_name = output_.c_str();
		OrtValue*   output      = nullptr;
		const auto  ran         = check( api_, api_->Run( session_, nullptr, &input_name, &value, 1, &output_name, 1, &output ) );
		api_->ReleaseValue( value );
		if ( !ran )
		{
			return std::unexpected( ran.error() );
		}

		auto tensor = floats( api_, output );
		api_->ReleaseValue( output );
		return tensor;
	}

	Result<std::vector<Tensor>> OnnxModel::run( std::span<const Input> inputs, std::span<const std::string> outputs )
	{
		// ONNX Runtime wants a pointer even for an empty tensor (a cache with nothing in it yet).
		static float nothing = 0.0F;

		std::vector<OrtValue*>   values;
		std::vector<std::string> input_names;
		values.reserve( inputs.size() );
		input_names.reserve( inputs.size() );
		const auto release = [&]( std::span<OrtValue*> list ) {
			for ( OrtValue* value : list )
			{
				if ( value != nullptr )
				{
					api_->ReleaseValue( value );
				}
			}
		};
		for ( const Input& input : inputs )
		{
			const auto type = input.type == Input::Type::Int64 ? ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64
			                : input.type == Input::Type::Bool  ? ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL
			                                                   : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
			// The runtime only reads inputs; its C API just has no const pointer for them.
			void*     data  = input.bytes > 0 ? const_cast<void*>( input.data ) : static_cast<void*>( &nothing );
			OrtValue* value = nullptr;
			if ( auto made = check( api_, api_->CreateTensorWithDataAsOrtValue( memory_, data, input.bytes, input.shape.data(), input.shape.size(), type, &value ) ); !made )
			{
				release( values );
				return fail( "input {}: {}", input.name, made.error().message );
			}
			values.push_back( value );
			input_names.emplace_back( input.name );
		}

		std::vector<const char*> in_names;
		std::vector<const char*> out_names;
		for ( const std::string& name : input_names )
		{
			in_names.push_back( name.c_str() );
		}
		for ( const std::string& name : outputs )
		{
			out_names.push_back( name.c_str() );
		}
		std::vector<OrtValue*> results( outputs.size(), nullptr );
		const auto             ran = check( api_, api_->Run( session_, nullptr, in_names.data(), values.data(), values.size(), out_names.data(), out_names.size(), results.data() ) );
		release( values );
		if ( !ran )
		{
			release( results );
			return std::unexpected( ran.error() );
		}

		std::vector<Tensor> tensors;
		tensors.reserve( results.size() );
		for ( std::size_t i = 0; i < results.size(); ++i )
		{
			auto tensor = floats( api_, results[i] );
			if ( !tensor )
			{
				release( results );
				return fail( "output {}: {}", outputs[i], tensor.error().message );
			}
			tensors.push_back( std::move( *tensor ) );
		}
		release( results );
		return tensors;
	}

	std::vector<std::string> OnnxModel::inputNames() const
	{
		std::vector<std::string> names;
		OrtAllocator*            allocator = nullptr;
		std::size_t              count     = 0;
		if ( !check( api_, api_->GetAllocatorWithDefaultOptions( &allocator ) ) || !check( api_, api_->SessionGetInputCount( session_, &count ) ) )
		{
			return names;
		}
		for ( std::size_t i = 0; i < count; ++i )
		{
			char* name = nullptr;
			if ( check( api_, api_->SessionGetInputName( session_, i, allocator, &name ) ) && name != nullptr )
			{
				names.emplace_back( name );
				ignore( api_, api_->AllocatorFree( allocator, name ) );
			}
		}
		return names;
	}

	std::vector<std::string> OnnxModel::outputNames() const
	{
		std::vector<std::string> names;
		OrtAllocator*            allocator = nullptr;
		std::size_t              count     = 0;
		if ( !check( api_, api_->GetAllocatorWithDefaultOptions( &allocator ) ) || !check( api_, api_->SessionGetOutputCount( session_, &count ) ) )
		{
			return names;
		}
		for ( std::size_t i = 0; i < count; ++i )
		{
			char* name = nullptr;
			if ( check( api_, api_->SessionGetOutputName( session_, i, allocator, &name ) ) && name != nullptr )
			{
				names.emplace_back( name );
				ignore( api_, api_->AllocatorFree( allocator, name ) );
			}
		}
		return names;
	}

	std::string OnnxModel::metadata( const char* key ) const
	{
		OrtModelMetadata* metadata  = nullptr;
		OrtAllocator*     allocator = nullptr;
		std::string       result;
		if ( !check( api_, api_->SessionGetModelMetadata( session_, &metadata ) ) )
		{
			return result;
		}
		char* value = nullptr;
		if ( check( api_, api_->GetAllocatorWithDefaultOptions( &allocator ) ) && check( api_, api_->ModelMetadataLookupCustomMetadataMap( metadata, allocator, key, &value ) ) && value != nullptr )
		{
			result = value;
			ignore( api_, api_->AllocatorFree( allocator, value ) );
		}
		api_->ReleaseModelMetadata( metadata );
		return result;
	}

} // namespace lexiglance::ocr
