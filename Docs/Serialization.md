# Serialization

[LevyeKit](../README.md) · [Documentation](README.md)


YAML serialization is an optional host-owned module. Enable it with
`-DLEVYE_WITH_SERIALIZATION=ON`.

The implementation uses yaml-cpp internally, but yaml-cpp types are not exposed
to game code. Reloadable game modules communicate with the serialization system
through LevyeKit's versioned `SerializationAPI`.

```cpp
#include <Levye/Modules/Serialization/Serialization.hpp>
```

## Custom Types

Game types can define which fields should be serialized with a free `Serialize`
function:

```cpp
struct PlayerSave
{
    std::string name = "Player";
    int score = 0;
    Vector2 position{};
};

template <typename Archive>
bool Serialize(Archive& archive, PlayerSave& player)
{
    return archive.Field("name", player.name) &&
           archive.Field("score", player.score) &&
           archive.Field("position", player.position);
}
```

The same function is used for both writing and reading.

```cpp
PlayerSave player;
player.name = "Nesmy";
player.score = 250;
player.position = { 120.0f, 80.0f };

const auto document = Levye::Serialization::Create();

if (document != Levye::InvalidDocumentHandle)
{
    Levye::Serialization::Write(document, "player", player);
    Levye::Serialization::Save(document, "save.yaml");

    Levye::Serialization::Destroy(document);
}
```

Loading uses the same type:

```cpp
const auto document = Levye::Serialization::Load("save.yaml");

if (document != Levye::InvalidDocumentHandle)
{
    PlayerSave player;

    if (Levye::Serialization::Read(document, "player", player))
    {
        // player now contains the serialized values.
    }

    Levye::Serialization::Destroy(document);
}
```

## Nested Types and Containers

Serializable types can contain other serializable types:

```cpp
struct InventoryItem
{
    std::string name;
    int amount = 0;
};

template <typename Archive>
bool Serialize(Archive& archive, InventoryItem& item)
{
    return archive.Field("name", item.name) &&
           archive.Field("amount", item.amount);
}

struct SaveGame
{
    PlayerSave player;
    std::vector<InventoryItem> inventory;
};

template <typename Archive>
bool Serialize(Archive& archive, SaveGame& save)
{
    return archive.Field("player", save.player) &&
           archive.Field("inventory", save.inventory);
}
```

`std::vector<T>` is supported for serializable element types, including nested
vectors such as `std::vector<std::vector<T>>`.

Common raylib data types can also participate directly in custom serialization:

* `Vector2`
* `Vector3`
* `Vector4`
* `Rectangle`
* `Color`

`Color` components are clamped to the valid `0`–`255` range when read.

## Optional and Required Fields

`Field()` is default-preserving when reading. If a field is missing from an
older save file, the existing value is left unchanged:

```cpp
struct Settings
{
    float volume = 1.0f;
    bool fullscreen = false;
};

template <typename Archive>
bool Serialize(Archive& archive, Settings& settings)
{
    return archive.Field("volume", settings.volume) &&
           archive.Field("fullscreen", settings.fullscreen);
}
```

This allows new fields with sensible defaults to be added without immediately
invalidating older save files.

Use `RequiredField()` when the field must exist:

```cpp
template <typename Archive>
bool Serialize(Archive& archive, PlayerSave& player)
{
    return archive.RequiredField("name", player.name) &&
           archive.Field("score", player.score) &&
           archive.Field("position", player.position);
}
```

## Low-Level Document API

The lower-level document API remains available when direct path-based access is
more appropriate:

```cpp
const auto document = Levye::Serialization::Create();

if (document != Levye::InvalidDocumentHandle)
{
    const bool written =
        Levye::Serialization::SetInt(document, "player.score", 250) &&
        Levye::Serialization::CreateArray(document, "items") &&
        Levye::Serialization::AppendObject(document, "items") &&
        Levye::Serialization::SetString(
            document,
            "items[0].name",
            "key"
        );

    if (written)
    {
        Levye::Serialization::Save(document, "save.yaml");
    }

    Levye::Serialization::Destroy(document);
}
```

Dotted keys and bracketed array indices can be combined. Missing intermediate
maps may be created during writes, while reads never create nodes. Array indices
must already exist before direct indexed writes.

Serialization documents are owned by the host and survive compatible game-module
hot reloads. Store only the document handle in persistent game state and destroy
it during final shutdown.

The current serialization service API uses `SERIALIZATION_API_VERSION` **6**.
The serialization API version is independent from both the LevyeKit release
version and `GAME_API_VERSION`.

[contributors-shield]: https://img.shields.io/github/contributors/Levye-Studio/LevyeKit.svg?style=for-the-badge
[contributors-url]: https://github.com/Levye-Studio/LevyeKit/graphs/contributors
[forks-shield]: https://img.shields.io/github/forks/Levye-Studio/LevyeKit.svg?style=for-the-badge
[forks-url]: https://github.com/Levye-Studio/LevyeKit/forks
[stars-shield]: https://img.shields.io/github/stars/Levye-Studio/LevyeKit.svg?style=for-the-badge
[stars-url]: https://github.com/Levye-Studio/LevyeKit/stargazers
[issues-shield]: https://img.shields.io/github/issues/Levye-Studio/LevyeKit.svg?style=for-the-badge
[issues-url]: https://github.com/Levye-Studio/LevyeKit/issues
[C++-shield]: https://img.shields.io/badge/C%2B%2B-00599C?style=for-the-badge&logo=cplusplus&logoColor=white
[C++-url]: https://isocpp.org/
