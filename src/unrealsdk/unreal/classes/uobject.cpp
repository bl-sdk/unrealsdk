#include "unrealsdk/pch.h"

#include "unrealsdk/config.h"
#include "unrealsdk/unreal/classes/uclass.h"
#include "unrealsdk/unreal/classes/ufunction.h"
#include "unrealsdk/unreal/classes/uobject.h"
#include "unrealsdk/unreal/classes/ustruct_funcs.h"
#include "unrealsdk/unreal/offset_list.h"
#include "unrealsdk/unreal/offsets.h"
#include "unrealsdk/unreal/prop_traits.h"
#include "unrealsdk/unreal/properties/zproperty.h"
#include "unrealsdk/unreal/structs/fname.h"
#include "unrealsdk/unreal/structs/fpropertychangeevent.h"
#include "unrealsdk/unreal/wrappers/bound_function.h"
#include "unrealsdk/unrealsdk.h"

namespace unrealsdk::unreal {

UNREALSDK_DEFINE_FIELDS_SOURCE_FILE(UObject, UNREALSDK_UOBJECT_FIELDS);

#ifdef UNREALSDK_INTERNAL_PATH_NAME

namespace {

/**
 * @brief Recursive helper to generate full object path name.
 *
 * @tparam T The type of string to get the name in.
 * @param obj The object to get the path name of.
 * @param stream The stream to push the object name onto.
 */
void iter_path_name(const UObject* obj, std::wstringstream& stream) {
    if (obj->Outer() != nullptr) {
        iter_path_name(obj->Outer(), stream);

        static const FName package_name = L"Package"_fn;
        if (obj->Outer()->Class()->Name() != package_name && obj->Outer()->Outer() != nullptr
            && obj->Outer()->Outer()->Class()->Name() == package_name) {
            stream << L':';
        } else {
            stream << L'.';
        }
    }
    stream << obj->Name();
}

}  // namespace

std::wstring UObject::get_path_name(void) const {
    std::wstringstream stream;
    iter_path_name(this, stream);
    return stream.str();
}

#else

std::wstring UObject::get_path_name(void) const {
    return unrealsdk::internal::uobject_path_name(this);
}

#endif

bool UObject::is_instance(const UClass* cls) const {
    return this->Class()->inherits(cls);
}

bool UObject::is_implementation(const UClass* iface, FImplementedInterface* impl_out) const {
    return this->Class()->implements(iface, impl_out);
}

template <>
BoundFunction UObject::get<UFunction, BoundFunction>(const UFunction* prop, size_t idx) const {
    if (idx != 0) {
        throw std::out_of_range("Functions cannot have an array index!");
    }

    // All the other property getters are const, since obviously a getter shouldn't modify the
    // object. Since calling a function may do so however, bound functions need a mutable reference.
    // This means we need const casts. This is technically undefined behaviour, but since our code
    // only passes the reference around, and never modifies the object, we should be fine.

    // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast)
    auto mutable_func = const_cast<UFunction*>(prop);
    auto mutable_obj = const_cast<UObject*>(this);
    // NOLINTEND(cppcoreguidelines-pro-type-const-cast)

    return {.func = mutable_func, .object = mutable_obj};
}
template <>
BoundFunction UObject::get<UFunction, BoundFunction>(const FName& name, size_t idx) const {
    return this->get<UFunction, BoundFunction>(this->Class()->find_func_and_validate(name), idx);
}

void UObject::post_edit_change_property(const FName& name) const {
    this->post_edit_change_property(this->Class()->find_prop(name));
}
void UObject::post_edit_change_property(ZProperty* prop) const {
    FPropertyChangedEvent event{prop};

    static const auto idx =
        config::get_int<size_t>("unrealsdk.uobject_post_edit_change_property_vf_index")
            .value_or(UNREALSDK_DEFAULT_POST_EDIT_CHANGE_PROPERTY_VF_IDX);

    this->call_virtual_function<void, FPropertyChangedEvent*>(idx, &event);
}

void UObject::post_edit_change_chain_property(ZProperty* prop,
                                              const std::vector<ZProperty*>& chain) const {
    FEditPropertyChain edit_chain{chain};
    FPropertyChangedChainEvent event{prop, &edit_chain};

    static const auto idx =
        config::get_int<size_t>("unrealsdk.uobject_post_edit_change_chain_property_vf_index")
            .value_or(UNREALSDK_DEFAULT_POST_EDIT_CHANGE_CHAIN_PROPERTY_VF_IDX);
    this->call_virtual_function<void, FPropertyChangedEvent*>(idx, &event);
}

void UObject::post_edit_change_chain_property(ZProperty* prop,
                                              std::initializer_list<ZProperty*> chain) const {
    const std::vector<ZProperty*> vector_chain{chain};
    this->post_edit_change_chain_property(prop, vector_chain);
}

}  // namespace unrealsdk::unreal
