"""
Companion Python semantic indexer for UnrealMCP.
Runs inside Unreal Engine 5.7 via PythonScriptPlugin (`unreal` module).
"""

import json
import unreal


def index_assets_semantic(path_prefix="/Game", class_filter="", limit=250):
    """
    Indexes Content Browser assets under `path_prefix` with dependencies,
    referencers, and basic metadata via the Unreal Python API.
    """
    asset_registry = unreal.AssetRegistryHelpers.get_asset_registry()
    ar_filter = unreal.ARFilter(
        package_paths=[path_prefix],
        recursive_paths=True,
    )
    assets = asset_registry.get_assets(ar_filter)

    dep_options = unreal.AssetRegistryDependencyOptions(
        include_soft_package_references=True,
        include_hard_package_references=True,
        include_searchable_names=False,
        include_soft_management_references=False,
        include_hard_management_references=False,
    )

    results = []
    for asset_data in assets:
        asset_class = str(asset_data.asset_class_path.asset_name)
        if class_filter and class_filter.lower() not in asset_class.lower():
            continue

        package_name = str(asset_data.package_name)
        deps = [
            str(d)
            for d in (asset_registry.get_dependencies(asset_data.package_name, dep_options) or [])
        ]
        refs = [
            str(r)
            for r in (asset_registry.get_referencers(asset_data.package_name, dep_options) or [])
        ]

        results.append(
            {
                "assetName": str(asset_data.asset_name),
                "packageName": package_name,
                "objectPath": str(asset_data.get_object_path_string()),
                "assetClass": asset_class,
                "dependencies": deps,
                "referencers": refs,
            }
        )
        if len(results) >= limit:
            break

    return json.dumps(
        {
            "pathPrefix": path_prefix,
            "returnedCount": len(results),
            "assets": results,
        },
        ensure_ascii=False,
    )


def find_assets_by_tag(tag_name, tag_value="", path_prefix="/Game"):
    """Finds assets matching an Asset Registry metadata tag."""
    asset_registry = unreal.AssetRegistryHelpers.get_asset_registry()
    ar_filter = unreal.ARFilter(package_paths=[path_prefix], recursive_paths=True)
    matches = []
    for asset_data in asset_registry.get_assets(ar_filter):
        val = asset_data.get_tag_value(tag_name)
        if val is not None and (not tag_value or tag_value.lower() in str(val).lower()):
            matches.append(
                {
                    "objectPath": str(asset_data.get_object_path_string()),
                    "assetClass": str(asset_data.asset_class_path.asset_name),
                    "tagValue": str(val),
                }
            )
    return json.dumps({"matches": matches}, ensure_ascii=False)
