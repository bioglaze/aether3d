#include "AudioSystem.hpp"
#include <sstream>
#include <string>
#include <vector>
#include <cstdint>
#include "AL/al.h"
#include "AL/alc.h"
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#include "Array.hpp"
#include "FileSystem.hpp"
#include "FileWatcher.hpp"
#include "System.hpp"

extern ae3d::FileWatcher fileWatcher;

struct ClipInfo
{
    ALuint bufID = 0;
    ALuint srcID = 0;
    std::string path;
    float lengthInSeconds = 0;
};

namespace AudioGlobal
{
    ALCdevice* device = nullptr;
    ALCcontext* context = nullptr;
    Array< ClipInfo > clips;
}

namespace
{
/**
 * WAVE structure which is used by .wav files.
 */
struct WAVE
{
    std::uint8_t chunkID[ 4 ];
    std::uint32_t chunkSize;
    std::uint8_t format[4];
    
    // Format sub chunk
    std::uint8_t subchunk1ID[ 4 ];
    std::uint32_t subchunk1Size;
    std::uint16_t audioFormat;
    std::uint16_t numChannels;
    std::uint32_t sampleRate;
    std::uint32_t bytesPerSecond;
    std::uint16_t blockAlign;
    std::uint16_t bitsPerSample;
    
    // Data sub chunk
    std::uint8_t subchunk2ID[ 4 ]; // Data sub chunk ID.
    std::uint32_t subchunk2Size; // Data sub chunk size.
    std::vector< unsigned char > data; // Chunk data.
};

const char * GetOpenALErrorString( int errID )
{
    if (errID == AL_NO_ERROR) return "";
    if (errID == AL_INVALID_NAME) return "Invalid name";
    if (errID == AL_INVALID_ENUM) return "Invalid enum";
    if (errID == AL_INVALID_VALUE) return "Invalid value";
    if (errID == AL_INVALID_OPERATION) return "Invalid operation";
    if (errID == AL_OUT_OF_MEMORY) return "Out of memory!";
    
    return "Unhandled OpenAL error type.";
}

void CheckOpenALError( const char* info )
{
    const ALenum err = alGetError();
    
    if (err != AL_NO_ERROR)
    {
        ae3d::System::Print( "OpenAL error (code %d: %s) for %s\n", err, GetOpenALErrorString( err ), info );
    }
}

void LoadOgg( const ae3d::FileSystem::FileContentsData& clipData, ClipInfo& info )
{
    if (AudioGlobal::device == nullptr)
    {
        return;
    }

    short* decoded = nullptr;
    int channels = 0;
    int samplerate = 0;
    const int len = stb_vorbis_decode_memory( clipData.data.data(), static_cast< int >( clipData.data.size() ), &channels, &samplerate, &decoded );
    
    if (len < 0)
    {
        ae3d::System::Print( "AudioSystem: Could not open %s\n", clipData.path.c_str() );
        return;
    }

    int error;
    stb_vorbis* vorbis = stb_vorbis_open_memory( clipData.data.data(), static_cast< int >( clipData.data.size() ), &error, nullptr );
    const stb_vorbis_info vinfo = stb_vorbis_get_info( vorbis );
    
    const ALenum format = vinfo.channels == 2 ? AL_FORMAT_STEREO16 : AL_FORMAT_MONO16;
    
    alBufferData( info.bufID, format, &decoded[0], len * vinfo.channels * 2, vinfo.sample_rate );

    info.lengthInSeconds = stb_vorbis_stream_length_in_seconds( vorbis );

    free( decoded );
    stb_vorbis_close( vorbis );
    CheckOpenALError("Loading ogg");
}

void LoadWav( const ae3d::FileSystem::FileContentsData& clipData, ClipInfo& info )
{
    if (AudioGlobal::device == nullptr)
    {
        return;
    }

    std::istringstream ifs( std::string( clipData.data.begin(), clipData.data.end() ) );

    WAVE wav = {};
    
    ifs.read( (char*)&wav.chunkID[ 0 ], 4 );
    if (wav.chunkID[0] != 'R' || wav.chunkID[1] != 'I' ||
        wav.chunkID[2] != 'F' || wav.chunkID[3] != 'F')
    {
        ae3d::System::Print( "LoadWav: %s is not a valid .wav file!\n", clipData.path.c_str() );
        return;
    }
    
    ifs.read( (char*)&wav.chunkSize, 4 );
    
    ifs.read( (char*)&wav.format[ 0 ], 4 );
    if (wav.format[0] != 'W' || wav.format[1] != 'A' ||
        wav.format[2] != 'V' || wav.format[3] != 'E')
    {
        ae3d::System::Print( "%s is not a valid .wav file!\n", clipData.path.c_str() );
        return;
    }
    
    ifs.read( (char*)&wav.subchunk1ID, 4 );
    if (wav.subchunk1ID[0] != 'f' || wav.subchunk1ID[1] != 'm' ||
        wav.subchunk1ID[2] != 't' || wav.subchunk1ID[3] != ' ')
    {
        ae3d::System::Print( "%s is not a valid .wav file!\n", clipData.path.c_str() );
        return;
    }
    
    ifs.read( (char*)&wav.subchunk1Size, 4 );
    if (wav.subchunk1Size == 18)
    {
        ae3d::System::Print( "%s is a non-PCM wave format, not supported!!\n", clipData.path.c_str() );
        return;
    }
    else if (wav.subchunk1Size == 40)
    {
        ae3d::System::Print( "%s is an extensible wave format, not supported!!\n", clipData.path.c_str() );
        return;
    }
    
    if (wav.subchunk1Size != 16)
    {
        ae3d::System::Print( "%s does not contain PCM audio data!\n", clipData.path.c_str() );
        return;
    }
    
    ifs.read( (char*)&wav.audioFormat, 2 );
    if (wav.audioFormat != 1)
    {
        ae3d::System::Print( "%s does not contain uncompressed PCM audio data!\n", clipData.path.c_str() );
        return;
    }
    
    ifs.read( (char*)&wav.numChannels,   2 );
    ifs.read( (char*)&wav.sampleRate,    4 );
    ifs.read( (char*)&wav.bytesPerSecond,4 );
    ifs.read( (char*)&wav.blockAlign,    2 );
    ifs.read( (char*)&wav.bitsPerSample, 2 );
    
    ifs.read( (char*)&wav.subchunk2ID, 4 );
    
    if (wav.subchunk2ID[0] != 'd' || wav.subchunk2ID[1] != 'a' ||
        wav.subchunk2ID[2] != 't' || wav.subchunk2ID[3] != 'a')
    {
        ae3d::System::Print( "%s does not contain data chunk!\n", clipData.path.c_str() );
        return;
    }
    
    ifs.read( (char*)&wav.subchunk2Size, 4 );
    
    // Data size is file size minus header size.
    // We get it by saving the current position, moving
    // to the EOF, checking EOF's position and moving back to
    // the saved location for data reading.
    const std::streampos dataPos = ifs.tellg();
    ifs.seekg( 0, std::ios::end );
    const std::streampos fileSize = ifs.tellg();
    const ALsizei dataSize = (ALsizei)fileSize - 44; // Header is 44 bytes.
    
    ifs.seekg( dataPos );
    
    wav.data.resize( dataSize );
    
    ifs.read( (char*)wav.data.data(), dataSize );
    
    ALenum format = AL_FORMAT_MONO8;
    
    if (wav.numChannels == 1 && wav.bitsPerSample == 8)
    {
        format = AL_FORMAT_MONO8;
    }
    else if (wav.numChannels == 2 && wav.bitsPerSample == 8)
    {
        format = AL_FORMAT_STEREO8;
    }
    else if (wav.numChannels == 1 && wav.bitsPerSample == 16)
    {
        format = AL_FORMAT_MONO16;
    }
    else if (wav.numChannels == 2 && wav.bitsPerSample == 16)
    {
        format = AL_FORMAT_STEREO16;
    }
    else
    {
        ae3d::System::Print( "Audio: Unknown format in file %s\n", clipData.path.c_str() );
    }

    alSourcei( info.srcID, AL_BUFFER, 0 );
    alBufferData( info.bufID, format, wav.data.data(), dataSize, wav.sampleRate );
    alSourcei( info.srcID, AL_BUFFER, info.bufID );
    CheckOpenALError( "Loading .wav data." );
    
    info.lengthInSeconds = dataSize / static_cast< float >(wav.bytesPerSecond);
}
}

void AudioReload( const std::string& path )
{
    for (ClipInfo *it = AudioGlobal::clips.elements; it != AudioGlobal::clips.elements + AudioGlobal::clips.count; ++it)
    {
        if (path == it->path)
        {
            const std::string extension = path.substr( path.length() - 3, path.length() );
            
            if (extension == "wav" || extension == "WAV")
            {
                LoadWav( ae3d::FileSystem::FileContents( path.c_str() ), *it );
            }
            else if (extension == "ogg" || extension == "OGG")
            {
                LoadOgg( ae3d::FileSystem::FileContents( path.c_str() ), *it );
            }
            else
            {
                ae3d::System::Print( "Unhandled file format %s\n", extension.c_str() );
            }
        }
    }
}

void ae3d::AudioSystem::Init()
{
    AudioGlobal::device = alcOpenDevice( nullptr );
    AudioGlobal::context = alcCreateContext( AudioGlobal::device, nullptr );
    alcMakeContextCurrent( AudioGlobal::context );
    
    if (!AudioGlobal::context)
    {
        ae3d::System::Print( "Error creating audio context!\n" );
    }
    
    alListener3f( AL_POSITION, 0, 0, 1 );
    CheckOpenALError( "AudioImpl::Init" );
}

void ae3d::AudioSystem::Deinit()
{
    for (ClipInfo *it = AudioGlobal::clips.elements; it != AudioGlobal::clips.elements + AudioGlobal::clips.count; ++it)
    {
        alSourceStopv( 1, &it->srcID );
        alDeleteSources( 1, &it->srcID );
        alDeleteBuffers( 1, &it->bufID );
    }
    
    alcMakeContextCurrent( nullptr );
    
    if (AudioGlobal::context != nullptr)
    {
        alcDestroyContext( AudioGlobal::context );
    }
    
    if (AudioGlobal::device != nullptr)
    {
        alcCloseDevice( AudioGlobal::device );
    }
}

unsigned ae3d::AudioSystem::GetClipIdForData( const FileSystem::FileContentsData& clipData )
{
    // Checks cache for an already loaded clip from the same path.
    for (unsigned i = 0; i < AudioGlobal::clips.count; ++i)
    {
        if (AudioGlobal::clips[ i ].path == clipData.path)
        {
            return i + 1;
        }
    }
    
    if (!clipData.isLoaded)
    {
        System::Print( "AudioSystem: File data %s not loaded!\n", clipData.path.c_str() );
        return 0;
    }

    const unsigned clipId = AudioGlobal::clips.count + 1;

    ClipInfo info;
    info.path = clipData.path;
    alGenBuffers( 1, &info.bufID );
    alGenSources( 1, &info.srcID );

    const std::string extension = clipData.path.substr( clipData.path.length() - 3, clipData.path.length() );
    
    if (extension == "wav" || extension == "WAV")
    {
        LoadWav( clipData, info );
    }
    else if (extension == "ogg" || extension == "OGG")
    {
        LoadOgg( clipData, info );
    }
    else
    {
        System::Print( "Unsupported audio file extension in %s. Must be .wav or .ogg.\n", clipData.path.c_str() );
    }
    
    AudioGlobal::clips.Add( info );

    alListener3f( AL_POSITION, 0.0f, 0.0f, 0.0f );
    alSource3f( info.srcID, AL_POSITION, 0.0f, 0.0f, 0.0f );
    alSourcei( info.srcID, AL_BUFFER, info.bufID );
    alSourcef( info.srcID, AL_GAIN, 1.0f );

    fileWatcher.AddFile( clipData.path, AudioReload );

    return clipId;
}

float ae3d::AudioSystem::GetClipLengthForId( unsigned handle )
{
    return handle < AudioGlobal::clips.count ? AudioGlobal::clips[ handle ].lengthInSeconds : 1;
}

void ae3d::AudioSystem::Play( unsigned clipId, bool isLooping )
{
    if (clipId >= AudioGlobal::clips.count + 1 || clipId == 0)
    {
        return;
    }
    
    const auto srcID = AudioGlobal::clips[ clipId - 1 ].srcID;
    
    ALint state;
    alGetSourcei( srcID, AL_SOURCE_STATE, &state );
    alSourcei( srcID, AL_LOOPING, isLooping ? AL_TRUE : AL_FALSE );
    
    if (state != AL_PLAYING)
    {
        alSourcePlay( srcID );
    }
}

void ae3d::AudioSystem::SetListenerPosition( float x, float y, float z )
{
    alListener3f( AL_POSITION, x, y, z );
}

void ae3d::AudioSystem::SetListenerOrientation( float forwardX, float forwardY, float forwardZ )
{
    const float vec[ 6 ] = { forwardX, forwardY, forwardZ, 0, 1, 0 };
    alListenerfv( AL_ORIENTATION, vec );
}
